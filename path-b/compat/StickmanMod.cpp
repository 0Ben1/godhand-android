#include "StickmanMod.h"
#include "GodHandIsoModel.h"
#include "GodlyHandManRouletteData.h"
#include "SummonerRouletteData.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <sys/mman.h>
#include <unordered_map>
#include <vector>
#include <unistd.h>

namespace pcsx2gs
{
    namespace
    {
        constexpr uintptr_t kRdramSize = 0x02000000u;

        // Verified PS2 guest addresses from SLUS_215.03
        constexpr uint32_t kAddrPlayerPtr = 0x00747a94u;         // Getplayer() -> cPl*
        constexpr uint32_t kAddrCoreSave = 0x00569b70u;          // static cCoreSave (lui 0x57 + addiu 0x9b70 @ 0x12c0a0)
        constexpr uint32_t kAddrDefaultHeapPtr = 0x003c3cf0u;    // default cHeap* (points to Heap 2 @ 0x00754220)
        constexpr uint32_t kAddrHeap2Struct = 0x00754220u;       // Heap 2 cHeap header (+0=base, +4=size, +8=flags)
        constexpr uint32_t kHeap2Base = 0x011c0000u;             // Heap 2 base from HeapInitAll_0x30ecf8
        constexpr uint32_t kHeap2OrigSize = 0x00e3b000u;         // 14.23 MB stock Heap 2 size ([0x011c0000..0x01ffb000))
        constexpr uint32_t kHeap2TrimmedSize = 0x00d3b000u;      // 13.23 MB after carving 1.0 MB Protected DLC Partition
        constexpr uint32_t kDlcPartitionBase = 0x01efb000u;      // [0x01efb000..0x01ffb000): 1.0 MB immortal DLC partition!
        constexpr uint32_t kDlcPartitionSize = 0x00100000u;      // 1,048,576 B (below EE stack @ 0x01ffb000..0x02000000)
        constexpr uint32_t kCjSaveRdramAddr = kDlcPartitionBase + kDlcPartitionSize - 0x80u;   // 64B RDRAM slot for Quick Save CJ persistence!
        constexpr uint32_t kCjSaveMagic = 0x434a5341u;             // "CJSA"
        constexpr uint32_t kAllySaveRdramAddr = kDlcPartitionBase + kDlcPartitionSize - 0x40u; // 64B RDRAM slot for Quick Save ally persistence!
        constexpr uint32_t kAllySaveMagic = 0x56455841u;         // "VEXA"
        constexpr uint32_t kAddrHeapLockFlags = 0x00747a34u;     // bit 0x00080000 blocks cHeap_allocFirstFit; bit 0x00100000 blocks CreateObj (0x3130e0)
        constexpr uint32_t kAddrSkillPowerTbl = 0x003bc7d0u;     // pl_skill_power_tbl (114 * 20 bytes)
        constexpr uint32_t kAddrCoreUsaDatPtr = 0x007479f8u;     // core_usa.bin DAT ptr (0x7474a0 + 0x558, [0..30]=Roulette TIM2s)
        constexpr uint16_t kRouletteMsgIdFirst = 0x30d1u;        // Bank 3 Roulette names [0x30d1..0x30ef] (31 entries)
        constexpr uint16_t kRouletteMsgIdLast = 0x30efu;
        constexpr uint32_t kAddrMeshNameGh00 = 0x0041b828u;      // "GH_00"
        constexpr uint32_t kAddrMeshNameGha00 = 0x0041b830u;     // "GHA_00"
        constexpr uint32_t kAddrMeshNameRh00 = 0x0041b838u;      // "RH_00"
        constexpr uint32_t kAddrMeshNameRh01 = 0x0041b840u;      // "RH_01"
        constexpr uint32_t kAddrMeshNameRh02 = 0x0041b848u;      // "RH_02"
        constexpr uint32_t kAddrMeshNameRh03 = 0x0041b850u;      // "RH_03"
        constexpr uint32_t kAddrMeshNameLh00 = 0x0041b858u;      // "LH_00"
        constexpr uint32_t kAddrMeshNameLh01 = 0x0041b860u;      // "LH_01"
        constexpr uint32_t kAddrMeshNameLh02 = 0x0041b868u;      // "LH_02"
        constexpr uint32_t kAddrMeshNameLh03 = 0x0041b870u;      // "LH_03"
        constexpr uint32_t kAddrMeshNameCort = 0x0041b878u;      // "cort"
        constexpr uint32_t kAddrMeshNameZglabR = 0x0041b890u;    // "ZglabR"
        constexpr uint32_t kAddrMeshNameZglabL = 0x0041b898u;    // "ZglabL"
        constexpr uint32_t kAddrEmManage = 0x005864f0u;          // static cEmManage (+0x500 head, +0x508 count)
        constexpr uint32_t kAddrDataManager = 0x005864e0u;       // static cDataManager (+0x08 slots array, 0x5c stride)
        constexpr uint32_t kAddrDamageManage = 0x00574380u;      // static cDamageManage
        constexpr uint32_t kAddrCollisionSolidManage = 0x00462fc0u; // static cCollisionSolidManage
        constexpr uint32_t kAddrSnd = 0x005fee00u;               // static cSnd (+0x18 active cSndBgmNode list head, +0x38 16-slot pool)
        constexpr uint16_t kSlotSummonChant = 0xff01u;           // Virtual slot in g_boundSlotMots for Vex summon_chant
        // CJ (GTA San Andreas) virtual MOT slots in g_boundSlotMots:
        constexpr uint16_t kSlotCjRunStop = 0xff10u;
        constexpr uint16_t kSlotCjJumpLaunch = 0xff11u;
        constexpr uint16_t kSlotCjJumpGlide = 0xff12u;
        constexpr uint16_t kSlotCjFallFall = 0xff13u;
        constexpr uint16_t kSlotCjJumpLand = 0xff14u;
        constexpr uint16_t kSlotCjClimbPull = 0xff15u;
        constexpr uint16_t kSlotCjClimbStand = 0xff16u;
        constexpr uint16_t kSlotCjClimbFinish = 0xff17u;
        constexpr uint16_t kSlotCjClimbIdle = 0xff18u;
        constexpr uint16_t kSlotCjBatSwing1 = 0xff20u;
        constexpr uint16_t kSlotCjBatSwing2 = 0xff21u;
        constexpr uint16_t kSlotCjBatSwing3 = 0xff22u;
        constexpr uint16_t kSlotCjPistolFire = 0xff23u;
        constexpr uint16_t kSlotCjPistolAim = 0xff24u;
        constexpr uint16_t kSlotCjGunButt = 0xff25u;
        constexpr uint16_t kSlotCjShotgunFire = 0xff26u;
        constexpr uint16_t kSlotCjSmgFire = 0xff27u;
        constexpr uint16_t kSlotCjRifleFire = 0xff28u;
        constexpr uint16_t kSlotCjRpgFire = 0xff29u;
        constexpr uint16_t kSlotCjReload = 0xff2au;
        constexpr uint16_t kSlotCjGunFwd = 0xff2bu;
        constexpr uint16_t kSlotCjGunBwd = 0xff2cu;
        constexpr uint16_t kSlotCjGunL = 0xff2du;
        constexpr uint16_t kSlotCjGunR = 0xff2eu;
        constexpr uint32_t kSummonerScratchSize = 0x2000u;       // 0x1800 Shadow-Target cPl proxy + 0x800 SetParam scratch
        constexpr uint32_t kDemonObjIdEm20 = 0x0220u;            // em/em20.dat (Purple 0x220, Green 0x221, Red 0x222)
        constexpr uint32_t kDemonKindPurple = 0x0220u;
        constexpr uint32_t kDemonKindGreen = 0x0221u;
        constexpr uint32_t kDemonKindRed = 0x0222u;

        // Hooked PS2 functions
        constexpr uint32_t kFnSetupModel = 0x00149738u;          // cModel_setupModel_0x149738
        constexpr uint32_t kFnModelDestroy = 0x001496c0u;        // cModel_destroy_0x1496c0
        constexpr uint32_t kFnCalcParts = 0x00149eb8u;           // cModel_calcParts_0x149eb8
        constexpr uint32_t kFnModelTrans = 0x0014a3e8u;          // cModel_Trans_0x14a3e8
        constexpr uint32_t kFnTransScreen = 0x0014a910u;         // cModel_Trans_screen_0x14a910
        constexpr uint32_t kFnTagSetScr = 0x0014aab8u;           // cModel_Tag_set_scr_0x14aab8
        constexpr uint32_t kFnSetTexExchange = 0x00149ad8u;      // cModel_setTextureExchange_0x149ad8
        constexpr uint32_t kFnArenaInit = 0x002a9498u;           // Arena_init_0x2a9498 (carves 1MB DLC partition!)
        constexpr uint32_t kFnHeapReset = 0x002a94f0u;           // cHeap_reset_0x2a94f0 (room Heap 2 reset & UI Heap 3 reset!)
        constexpr uint32_t kFnEventEndPlay = 0x00297128u;        // cEvent_endPlay_0x297128
        constexpr uint32_t kFnEventFreeData = 0x002962f0u;       // cEvent_freeData_0x2962f0
        constexpr uint32_t kFnComboStartNext = 0x00126918u;      // ComboObj_startNext_0x126918
        constexpr uint32_t kFnStartSkill = 0x001269e0u;          // func_001269E0_0x1269e0
        constexpr uint32_t kFnPlayMotion = 0x002a8578u;          // func_002A8578_0x2a8578
        constexpr uint32_t kFnGetComboMax = 0x001fb830u;         // cCoreSave_getComboMax_0x1fb830
        constexpr uint32_t kFnDashAttack = 0x0010de70u;          // func_0010DE70_0x10de70 (state 0x0c Dash+Sq/Tri/X)
        constexpr uint32_t kFnStompState = 0x0010f720u;          // func_0010F720_0x10f720 (state 0x11 Downed O Stomp)
        constexpr uint32_t kFnGetMessageAddr = 0x002aead0u;      // cMessage_getMessageAddr_0x2aead0 (Bank 3 Roulette text!)

        // Vex (Demon Summoner) allied demon AI, faction flip, and target-safety hooks
        constexpr uint32_t kFnEmManageMain = 0x00290250u;        // cEmManage_Main_0x290250
        constexpr uint32_t kFnEm00Move = 0x00208be0u;            // cEm00::Move (vtable +0x28)
        constexpr uint32_t kFnGetplayer = 0x002db6b0u;           // Getplayer_0x2db6b0
        constexpr uint32_t kFnCreateDamageGive = 0x001fe0e8u;    // cDamageManage_CreateDamageGive_0x1fe0e8
        constexpr uint32_t kFnCreateDamageTake = 0x001fe218u;    // cDamageManage_CreateDamageTake_0x1fe218
        constexpr uint32_t kFnDamageSetTeam = 0x001fd988u;       // cDamage::setTeam_0x1fd988 (a0=slot, a1=team)
        constexpr uint32_t kFnDamageGiveCheck = 0x001fcf20u;     // cDamageGive::CheckHit_0x1fcf20 (a0=cDamageGive*)
        constexpr uint32_t kFnCreateObj = 0x0030fa98u;           // CreateObj_0x30fa98 (tracks Ally Demon projectiles/shockwaves!)
        constexpr uint32_t kFnIsTargetValid = 0x002909b8u;       // cEmManage_IsTargetValid_0x2909b8 (validates pl+0x640 lock target)
        constexpr uint32_t kFnGetTargetNear = 0x00290a08u;       // cEmManage_GetTargetNear_0x290a08
        constexpr uint32_t kFnGetTargetInCone = 0x00291010u;     // cEmManage_GetTargetInCone_0x291010 (primary punch/homing/camera targeter!)
        constexpr uint32_t kFnGetTargetInRadius = 0x00291b90u;   // cEmManage_GetTargetInRadius_0x291b90 (contextual grab/stomp targeter!)
        constexpr uint32_t kFnCountEmNearerPlayer = 0x002917f8u; // cEmManage_countEmNearerPlayer_0x2917f8 (unblocks Ally & hostile-vs-ally attacks at Lv1/2!)
        constexpr uint32_t kFnIsEnemyAlive = 0x002d0c10u;        // cSnd_IsEnemyAlive_0x2d0c10
        constexpr uint32_t kFnCountLiveByKind = 0x002919c0u;     // cEmManage_CountLiveByKind_0x2919c0 (stops non-demon thugs freezing!)
        constexpr uint32_t kFnDarkWorldUpdate = 0x00291d48u;     // func_00291D48 (sole DarkWorld/DarkSky/Fog updater!)
        constexpr uint32_t kFnRegisterMiddleBossBar = 0x0013f558u; // cCockMiddleBoss::registerEnemy (hides ally from red Boss HP bar!)
        constexpr uint32_t kFnCkEnemyActiveNear = 0x002919f8u;   // cEmManage_ckEnemyActiveNear_0x2919f8
        constexpr uint32_t kFnScenarioMove = 0x002c3678u;        // cScenario_move_0x2c3678 (hides Allies from 47+ stage gate scripts!)
        constexpr uint32_t kFnRoomMove = 0x002c3500u;            // cRoom_move_0x2c3500 (hides Allies from room-clear & jump-point checks!)
        constexpr uint32_t kFnTaskWorkStep = 0x002d57c8u;        // cTaskWork_step_0x2d57c8 (hides Allies across PS2 EE coroutine thread switches!)
        constexpr uint32_t kFnTransFrame = 0x0015fba8u;          // Trans_0x15fba8 (restores Allies before VSync/QuickSave after stage scripts finish!)
        constexpr uint32_t kFnColiseumCountLive = 0x001ef8b8u;   // ColiseumBattle_CountLiveEnemies_0x1ef8b8 (Arena clear counter!)
        constexpr uint32_t kFnEmManageGetEm = 0x00290868u;       // cEmManage_GetEm_0x290868 (stage-script enemy lookup!)
        constexpr uint32_t kFnEmManageCountKind = 0x00290988u;   // cEmManage_countKind_0x290988
        constexpr uint32_t kFnEmManageCkEmNear = 0x00291ac8u;    // cEmManage_ckEmNear_0x291ac8
        constexpr uint32_t kFnEmManageReleaseAll = 0x002908c0u;  // cEmManage_ReleaseEmAll_0x2908c0
        constexpr uint32_t kFnEmSetParamRoomInit = 0x00294b38u;  // cEmSetParam_roomInit_0x294b38
        constexpr uint32_t kFnEmSetParamSaveDemon = 0x002956f0u; // func_002956F0_0x2956f0 (saves released Demons to 0x586ac0[0..1] respawn slots!)
        constexpr uint32_t kFnSndBgmFadeOutAll = 0x002d2178u;    // cSnd_BgmFadeOutAll_0x2d2178 (fades BGM bank; purges unstarted/dup zombie nodes!)
        constexpr uint32_t kFnEm00HitReaction = 0x00254450u;     // cEm00_hitReaction_0x254450
        constexpr uint32_t kFnSetPlCatched = 0x002930f0u;        // cEmManage_SetPlCatched_0x2930f0
        constexpr uint32_t kFnCkPlCatched = 0x00293100u;         // cEmManage_CkPlCatched_0x293100 (per-ally catch state for hostiles!)
        constexpr uint32_t kFnCanStartGrab = 0x00270d00u;        // func_00270D00_0x270d00 (enemy grab-lunge eligibility!)
        constexpr uint32_t kFnCanGrabTarget = 0x00270db0u;       // func_00270DB0_0x270db0 (universal enemy grab-connect check!)
        constexpr uint32_t kFnPlSetCatched = 0x00129718u;        // cPl_SetCatchedByEnemy_0x129718 (routes enemy grabs onto Allied Demons!)
        constexpr uint32_t kFnRegisterCirclePrompt = 0x001f7858u;// RegisterCircleActionPrompt_0x1f7858 (blocks remote ally-caused Circle popups!)
        constexpr uint32_t kFnDataMgrLoadSeWait = 0x001feaa0u;   // cDataManager_loadSeWait_0x1feaa0 (skip DVD SE yield during ally spawn)

        // Unhooked PS2 helper functions called directly during live mid-game hot-swap & summoning
        constexpr uint32_t kFnEspSpawnPos = 0x00306838u;         // cEsp_SpawnPos(bank, espId, 0, vec4Addr, -1) with f12=scale!
        constexpr uint32_t kFnEspFindEntry = 0x00306030u;        // cEspManager_findEntry(0x7419a0, bank, espId) -> EST ptr or 0
        constexpr uint32_t kFnOmbeSetup = 0x001bb548u;           // cOmbe::Setup(ombe, owner, velVecPtr, subtype) — real flying fireballs!
        constexpr uint32_t kFnRemoveMesh = 0x0014b798u;          // cModel_removeMesh_0x14b798
        constexpr uint32_t kFnAllocMeshSlot = 0x00149310u;       // GetActiveState_149310_0x149310
        constexpr uint32_t kFnBboxInit = 0x001f8a40u;            // cBoundingBox_0x1f8a40
        constexpr uint32_t kFnBboxDtor = 0x001f8a60u;            // func_001F8A60_0x1f8a60
        constexpr uint32_t kFnSetupMesh = 0x00148420u;           // func_00148420_0x148420
        constexpr uint32_t kFnAddMesh = 0x0014b640u;             // cModel_addMesh_0x14b640
        constexpr uint32_t kFnGetMeshByIdx = 0x0014b6f8u;        // cModel_getMeshPtr_0x14b6f8
        constexpr uint32_t kFnGetMeshByName = 0x0014b730u;       // cModel_getMeshPtr_14B730_0x14b730
        constexpr uint32_t kFnHeapAlloc = 0x0030ee08u;           // EnsureInitThenForward_2A9538_30EE08_0x30ee08
        constexpr uint32_t kFnHeapAllocDirect = 0x002a9538u;     // cHeap_allocFirstFit_0x2a9538(a0=heap, a1=size, a2=align)
        constexpr uint32_t kFnHeapShrink = 0x002a9648u;          // cHeap_shrink_0x2a9648(a0=heap, a1=ptr, a2=newSize, a3=align)
        constexpr uint32_t kFnHeapFree = 0x002a9680u;            // cHeap_free_0x2a9680(a0=*(ptr-0x20), a1=ptr)
        constexpr uint32_t kFnDvdReadAlloc = 0x00200cb0u;        // cDvd_ReadAlloc_0x200cb0(this, path, outPtr, heap, ...)
        constexpr uint32_t kFnDataMgrIsLoaded = 0x001fe9b8u;     // cDataManager_isLoaded_0x1fe9b8
        constexpr uint32_t kFnDataMgrFindKind = 0x001fee00u;     // cDataManager_findKind_0x1fee00
        constexpr uint32_t kFnDataMgrFindFreeSlot = 0x001feea0u; // cDataManager_findFreeSlot_0x1feea0
        constexpr uint32_t kFnDataSlotStartLoad = 0x001ff180u;   // func_001FF180_0x1ff180
        constexpr uint32_t kFnDataSlotUpdateReady = 0x001ff238u; // UpdateStateReady_1FF238_0x1ff238
        constexpr uint32_t kFnDataSlotIncRef = 0x001ff090u;      // func_001FF090_0x1ff090
        constexpr uint32_t kFnDataSlotQueueSe = 0x001ff4d0u;     // AddQueueEntry_1FF4D0_0x1ff4d0
        constexpr uint32_t kFnEmManageEntryEm = 0x002905d0u;     // cEmManage_EntryEm_0x2905d0
        constexpr uint32_t kFnEmManageReleaseEm = 0x00290770u;   // cEmManage_ReleaseEm_0x290770
        constexpr uint32_t kFnSndSeCallGlobal = 0x002b46f0u;     // cSnd_SeCallGlobal_0x2b46f0
        constexpr uint32_t kFnSndBgmNodeRelease = 0x002ccb10u;   // cSndBgmNode_Release_0x2ccb10 (stops/resets ADX, unlinks, frees slot)
        constexpr uint32_t kFnAddGameLevelPt = 0x001fa280u;      // cCoreSave_addGameLevelPoint_0x1fa280
        constexpr uint32_t kFnIsMotEnd = 0x00157c18u;            // cModel_motionAdvance_0x157c18(a0=obj) -> advances mtb3+SEQ, returns 1 on end
        constexpr uint32_t kFnEmPlayPairMot = 0x0023a300u;       // cEm00_playPairedVictimMot_0x23a300(a0=grabberEm, a1=motIdx, f12=0)
        constexpr uint32_t kFnSnapToGrabber = 0x001299f0u;       // cPl_snapToGrabber_0x1299f0(a0=victim, a1=grabber, a2=vec4, a3=mode, f12=0)
        constexpr uint32_t kFnRootRotApply = 0x0014f9f0u;        // cModel_applyRootRotDelta_0x14f9f0(a0=obj, f12=1.0f)
        constexpr uint32_t kFnRootPosApply = 0x0014f928u;        // cModel_applyRootPosDelta_0x14f928(a0=obj, f12=1.0f)
        constexpr uint32_t kFnIkSolve = 0x00152a20u;             // IK_InverseKinematics_0x152a20(a0=obj+0x448, a1=obj)
        constexpr uint32_t kFnCalcMatrix = 0x0014a038u;          // cModel_calcWorldParts_0x14a038(a0=obj)
        constexpr uint32_t kFnCollisionSolidSetActive = 0x001351d8u; // cCollisionSolidManage_SetActive_0x1351d8(0x462fc0, obj, active)

        // R5900Context GPR offsets (each 128-bit reg is 16 bytes; pc at 0x200)
        constexpr size_t kCtxV0 = 0x020u;
        constexpr size_t kCtxA0 = 0x040u;
        constexpr size_t kCtxA1 = 0x050u;
        constexpr size_t kCtxA2 = 0x060u;
        constexpr size_t kCtxA3 = 0x070u;
        constexpr size_t kCtxT0 = 0x080u;
        constexpr size_t kCtxT1 = 0x090u;
        constexpr size_t kCtxT2 = 0x0a0u;
        constexpr size_t kCtxSp = 0x1d0u;
        constexpr size_t kCtxRa = 0x1f0u;
        constexpr size_t kCtxPc = 0x200u;
        constexpr size_t kCtxInDelaySlot = 0x55cu;
        // Verified from libgodhand.so disassembly of func_002A8578 & cEm00_GetPlMotion_0x23a300:
        // R5900Context::f[12] sits at +0x614 and f[13] sits at +0x618!
        constexpr size_t kCtxF12 = 0x614u;
        constexpr size_t kCtxF13 = 0x618u;
        // Verified sizeof(R5900Context) == 0x6a0 from EeScheduler::checkpointDue (sub x12, x10, #0x6a0)
        constexpr size_t kCtxSaveSize = 0x6a0u;
        // Verified PS2Runtime::m_scheduler offset in FastDispatchGuestBranch & PS2Runtime::dispatchGuestBranch
        constexpr size_t kRuntimeSchedOffset = 0x7fa00u;

        // Global atomic config
        std::atomic<int> g_desiredModel{0};
        std::atomic<bool> g_movesetEnabled{false};
        std::atomic<PfnSaveStateLoadCount> g_fnSaveStateLoadCount{nullptr};
        std::atomic<uint64_t *> g_eeDeferredPtr{nullptr};
        std::atomic<uint64_t *> g_eeDeferBudgetPtr{nullptr};
        // Zero-initialized immutable dummy EeScheduler swapped into runtime+0x7fa00 ONLY
        // during synchronous CallGuestFn() calls so dispatchGuestBranch / eeCheckpointDue
        // NEVER yield mid-function and NEVER dereference NULL on fallback dispatch.
        alignas(64) uint8_t g_atomicDummySched[0x2000]{};

        // Saved original guest dispatch pointers & table metadata for multi-step CallGuestFn
        PfnPs2GuestFunc *g_dispatchTable = nullptr;
        uint32_t g_dispatchTableBase = 0u;
        uint32_t g_dispatchTableEnd = 0u;
        uint32_t g_dispatchTableCount = 0u;

        PfnPs2GuestFunc g_origSetupModel = nullptr;
        PfnPs2GuestFunc g_origModelDestroy = nullptr;
        PfnPs2GuestFunc g_origCalcParts = nullptr;
        PfnPs2GuestFunc g_origModelTrans = nullptr;
        PfnPs2GuestFunc g_origTransScreen = nullptr;
        PfnPs2GuestFunc g_origTagSetScr = nullptr;
        PfnPs2GuestFunc g_origSetTexExchange = nullptr;
        PfnPs2GuestFunc g_origArenaInit = nullptr;
        PfnPs2GuestFunc g_origHeapReset = nullptr;
        PfnPs2GuestFunc g_origEventEndPlay = nullptr;
        PfnPs2GuestFunc g_origEventFreeData = nullptr;
        PfnPs2GuestFunc g_origComboStartNext = nullptr;
        PfnPs2GuestFunc g_origStartSkill = nullptr;
        PfnPs2GuestFunc g_origPlayMotion = nullptr;
        PfnPs2GuestFunc g_origGetComboMax = nullptr;
        PfnPs2GuestFunc g_origDashAttack = nullptr;
        PfnPs2GuestFunc g_origStompState = nullptr;
        PfnPs2GuestFunc g_origGetMessageAddr = nullptr;

        PfnPs2GuestFunc g_origEmManageMain = nullptr;
        PfnPs2GuestFunc g_origEm00Move = nullptr;
        PfnPs2GuestFunc g_origGetplayer = nullptr;
        PfnPs2GuestFunc g_origCreateDamageGive = nullptr;
        PfnPs2GuestFunc g_origCreateDamageTake = nullptr;
        PfnPs2GuestFunc g_origDamageSetTeam = nullptr;
        PfnPs2GuestFunc g_origDamageGiveCheck = nullptr;
        PfnPs2GuestFunc g_origCreateObj = nullptr;
        PfnPs2GuestFunc g_origIsTargetValid = nullptr;
        PfnPs2GuestFunc g_origGetTargetNear = nullptr;
        PfnPs2GuestFunc g_origGetTargetInCone = nullptr;
        PfnPs2GuestFunc g_origGetTargetInRadius = nullptr;
        PfnPs2GuestFunc g_origCountEmNearerPlayer = nullptr;
        PfnPs2GuestFunc g_origIsEnemyAlive = nullptr;
        PfnPs2GuestFunc g_origCountLiveByKind = nullptr;
        PfnPs2GuestFunc g_origDarkWorldUpdate = nullptr;
        PfnPs2GuestFunc g_origRegisterMiddleBossBar = nullptr;
        PfnPs2GuestFunc g_origCkEnemyActiveNear = nullptr;
        PfnPs2GuestFunc g_origScenarioMove = nullptr;
        PfnPs2GuestFunc g_origRoomMove = nullptr;
        PfnPs2GuestFunc g_origTaskWorkStep = nullptr;
        PfnPs2GuestFunc g_origTransFrame = nullptr;
        PfnPs2GuestFunc g_origColiseumCountLive = nullptr;
        PfnPs2GuestFunc g_origEmManageGetEm = nullptr;
        PfnPs2GuestFunc g_origEmManageCountKind = nullptr;
        PfnPs2GuestFunc g_origEmManageCkEmNear = nullptr;
        PfnPs2GuestFunc g_origEmManageReleaseAll = nullptr;
        PfnPs2GuestFunc g_origEmSetParamRoomInit = nullptr;
        PfnPs2GuestFunc g_origEmSetParamSaveDemon = nullptr;
        PfnPs2GuestFunc g_origSndBgmFadeOutAll = nullptr;
        PfnPs2GuestFunc g_origEm00HitReaction = nullptr;
        PfnPs2GuestFunc g_origSetPlCatched = nullptr;
        PfnPs2GuestFunc g_origCkPlCatched = nullptr;
        PfnPs2GuestFunc g_origCanStartGrab = nullptr;
        PfnPs2GuestFunc g_origCanGrabTarget = nullptr;
        PfnPs2GuestFunc g_origPlSetCatched = nullptr;
        PfnPs2GuestFunc g_origRegisterCirclePrompt = nullptr;
        PfnPs2GuestFunc g_origLoadSeWait = nullptr;
        PfnPs2GuestFunc g_origDataMgrFindFreeSlot = nullptr;
        PfnPs2GuestFunc g_origHeapShrink = nullptr;
        PfnPs2GuestFunc g_origDvdReadAlloc = nullptr;
        PfnPs2GuestFunc g_origHeapFreeHook = nullptr;
        PfnPs2GuestFunc g_origHeapAllocSpill = nullptr;

        PfnPs2GuestFunc g_fnEspSpawnPos = nullptr;
        PfnPs2GuestFunc g_fnEspFindEntry = nullptr;
        PfnPs2GuestFunc g_fnOmbeSetup = nullptr;

        PfnPs2GuestFunc g_fnRemoveMesh = nullptr;
        PfnPs2GuestFunc g_fnAllocMeshSlot = nullptr;
        PfnPs2GuestFunc g_fnBboxInit = nullptr;
        PfnPs2GuestFunc g_fnBboxDtor = nullptr;
        PfnPs2GuestFunc g_fnSetupMesh = nullptr;
        PfnPs2GuestFunc g_fnAddMesh = nullptr;
        PfnPs2GuestFunc g_fnGetMeshByIdx = nullptr;
        PfnPs2GuestFunc g_fnGetMeshByName = nullptr;
        PfnPs2GuestFunc g_fnHeapAlloc = nullptr;
        PfnPs2GuestFunc g_fnHeapAllocDirect = nullptr;
        PfnPs2GuestFunc g_fnHeapFree = nullptr;
        PfnPs2GuestFunc g_fnDataMgrIsLoaded = nullptr;
        PfnPs2GuestFunc g_fnDataMgrFindKind = nullptr;
        PfnPs2GuestFunc g_fnDataMgrFindFreeSlot = nullptr;
        PfnPs2GuestFunc g_fnDataSlotStartLoad = nullptr;
        PfnPs2GuestFunc g_fnDataSlotUpdateReady = nullptr;
        PfnPs2GuestFunc g_fnDataSlotIncRef = nullptr;
        PfnPs2GuestFunc g_fnDataSlotQueueSe = nullptr;
        PfnPs2GuestFunc g_fnEmManageEntryEm = nullptr;
        PfnPs2GuestFunc g_fnEmManageReleaseEm = nullptr;
        PfnPs2GuestFunc g_fnSndSeCallGlobal = nullptr;
        PfnPs2GuestFunc g_fnSndBgmNodeRelease = nullptr;
        PfnPs2GuestFunc g_fnAddGameLevelPt = nullptr;
        PfnPs2GuestFunc g_fnIsMotEnd = nullptr;
        PfnPs2GuestFunc g_fnEmPlayPairMot = nullptr;
        PfnPs2GuestFunc g_fnSnapToGrabber = nullptr;
        PfnPs2GuestFunc g_fnRootRotApply = nullptr;
        PfnPs2GuestFunc g_fnRootPosApply = nullptr;
        PfnPs2GuestFunc g_fnIkSolve = nullptr;
        PfnPs2GuestFunc g_fnCalcMatrix = nullptr;
        PfnPs2GuestFunc g_fnCollisionSolidSetActive = nullptr;

        // Safe RDRAM helpers
        inline bool ValidRdram(uint32_t addr, uint32_t len)
        {
            return addr >= 0x00001000u && addr <= (kRdramSize - len);
        }
        inline uint8_t ReadU8(const uint8_t *r, uint32_t a) { return (r && ValidRdram(a, 1u)) ? r[a] : 0u; }
        inline uint16_t ReadU16(const uint8_t *r, uint32_t a)
        {
            if (!r || !ValidRdram(a, 2u)) return 0u;
            uint16_t v = 0; std::memcpy(&v, r + a, 2); return v;
        }
        inline int16_t ReadI16(const uint8_t *r, uint32_t a)
        {
            return static_cast<int16_t>(ReadU16(r, a));
        }
        inline void WriteI16(uint8_t *r, uint32_t a, int16_t v)
        {
            if (r && ValidRdram(a, 2u)) std::memcpy(r + a, &v, 2);
        }
        inline int64_t NowMonoMs()
        {
            return std::chrono::duration_cast<std::chrono::milliseconds>(
                       std::chrono::steady_clock::now().time_since_epoch())
                .count();
        }
        inline uint32_t ReadU32(const uint8_t *r, uint32_t a)
        {
            if (!r || !ValidRdram(a, 4u)) return 0u;
            uint32_t v = 0; std::memcpy(&v, r + a, 4); return v;
        }
        inline int32_t ReadI32(const uint8_t *r, uint32_t a) { return static_cast<int32_t>(ReadU32(r, a)); }
        inline float ReadF32(const uint8_t *r, uint32_t a)
        {
            if (!r || !ValidRdram(a, 4u)) return 0.0f;
            float v = 0.0f; std::memcpy(&v, r + a, 4); return std::isfinite(v) ? v : 0.0f;
        }
        inline void WriteU16(uint8_t *r, uint32_t a, uint16_t v)
        {
            if (r && ValidRdram(a, 2u)) std::memcpy(r + a, &v, 2);
        }
        inline void WriteU32(uint8_t *r, uint32_t a, uint32_t v)
        {
            if (r && ValidRdram(a, 4u)) std::memcpy(r + a, &v, 4);
        }
        inline void WriteF32(uint8_t *r, uint32_t a, float v)
        {
            if (r && ValidRdram(a, 4u) && std::isfinite(v)) std::memcpy(r + a, &v, 4);
        }
        inline uint32_t AlignUp32(uint32_t v, uint32_t a) { return (v + a - 1u) & ~(a - 1u); }

        inline uint32_t ReadCtxU32(const void *ctx, size_t off)
        {
            if (!ctx) return 0u;
            uint32_t v = 0; std::memcpy(&v, reinterpret_cast<const uint8_t *>(ctx) + off, 4); return v;
        }
        inline void WriteCtxU32(void *ctx, size_t off, uint32_t v)
        {
            if (!ctx) return;
            uint8_t *p = reinterpret_cast<uint8_t *>(ctx) + off;
            std::memset(p, 0, 16);
            std::memcpy(p, &v, 4);
        }
        inline void WriteCtxPc(void *ctx, uint32_t pc)
        {
            if (!ctx) return;
            std::memcpy(reinterpret_cast<uint8_t *>(ctx) + kCtxPc, &pc, 4);
        }
        inline void WriteCtxF32(void *ctx, size_t off, float v)
        {
            if (!ctx || !std::isfinite(v)) return;
            std::memcpy(reinterpret_cast<uint8_t *>(ctx) + off, &v, 4);
        }

        // RAII guard making a synchronous recompiled guest helper call 100% atomic:
        // suppresses EE scheduler checkpoint yields and VBlank/IRQ reschedule flags without
        // losing any pending cycles/IRQs on the real EeScheduler or dereferencing NULL.
        struct ScopedAtomicGuestCall
        {
            void **schedSlot = nullptr;
            void *savedSched = nullptr;
            uint64_t *defPtr = nullptr;
            uint64_t *budPtr = nullptr;
            uint64_t savedDef = 0u;
            uint64_t savedBud = 0u;

            explicit ScopedAtomicGuestCall(void *runtime)
            {
                if (runtime)
                {
                    schedSlot = reinterpret_cast<void **>(
                        reinterpret_cast<uint8_t *>(runtime) + kRuntimeSchedOffset);
                    savedSched = *schedSlot;
                    *schedSlot = g_atomicDummySched;
                }
                defPtr = g_eeDeferredPtr.load(std::memory_order_acquire);
                budPtr = g_eeDeferBudgetPtr.load(std::memory_order_acquire);
                if (defPtr && budPtr)
                {
                    savedDef = *defPtr;
                    savedBud = *budPtr;
                    *defPtr = 0u;
                    *budPtr = 0x7fffffffffffffffull;
                }
            }

            ~ScopedAtomicGuestCall()
            {
                if (defPtr && budPtr)
                {
                    *defPtr = savedDef;
                    *budPtr = savedBud;
                }
                if (schedSlot)
                {
                    *schedSlot = savedSched;
                }
            }
        };

        // Safely and ATOMICALLY invokes a compiled PS2 guest function while preserving the full
        // R5900Context (GPRs, HI/LO, delay slot, FPU, PC) and preventing mid-call scheduler yields.
        uint32_t CallGuestFn(PfnPs2GuestFunc fn, uint32_t fnGuestPc,
                             uint8_t *rdram, void *ctx, void *runtime,
                             uint32_t a0 = 0, uint32_t a1 = 0, uint32_t a2 = 0, uint32_t a3 = 0,
                             uint32_t t0 = 0, uint32_t t1 = 0, uint32_t t2 = 0,
                             uint32_t stackBump = 0x80u,
                             bool *outCompleted = nullptr,
                             bool setF12 = false, float f12Arg = 0.0f,
                             bool setF13 = false, float f13Arg = 0.0f)
        {
            if (outCompleted)
                *outCompleted = false;
            if (!fn || !ctx || !rdram)
                return 0u;
            alignas(16) uint8_t saved[kCtxSaveSize];
            std::memcpy(saved, ctx, sizeof(saved));
            const uint32_t oldSp = ReadCtxU32(ctx, kCtxSp);
            WriteCtxU32(ctx, kCtxSp, (oldSp - stackBump) & ~0xfu);
            WriteCtxU32(ctx, kCtxA0, a0);
            WriteCtxU32(ctx, kCtxA1, a1);
            WriteCtxU32(ctx, kCtxA2, a2);
            WriteCtxU32(ctx, kCtxA3, a3);
            WriteCtxU32(ctx, kCtxT0, t0);
            WriteCtxU32(ctx, kCtxT1, t1);
            WriteCtxU32(ctx, kCtxT2, t2);
            if (setF12)
                WriteCtxF32(ctx, kCtxF12, f12Arg);
            if (setF13)
                WriteCtxF32(ctx, kCtxF13, f13Arg);
            WriteCtxU32(ctx, kCtxRa, 0x00000000u);
            uint32_t zeroDelay = 0u;
            std::memcpy(reinterpret_cast<uint8_t *>(ctx) + kCtxInDelaySlot, &zeroDelay, 4u);
            WriteCtxPc(ctx, fnGuestPc);

            {
                ScopedAtomicGuestCall atomicGuard(runtime);
                fn(rdram, ctx, runtime);
            }

            const uint32_t endPc = ReadCtxU32(ctx, kCtxPc);
            const bool completed = (endPc == 0x00000000u);
            const uint32_t retV0 = ReadCtxU32(ctx, kCtxV0);
            std::memcpy(ctx, saved, sizeof(saved));
            if (outCompleted)
                *outCompleted = completed;
            if (!completed)
            {
                static uint32_t s_abortLogCount = 0u;
                if (s_abortLogCount < 16u)
                {
                    ++s_abortLogCount;
                    std::fprintf(stderr,
                                 "[char-mod] WARNING: CallGuestFn(0x%08x) aborted early at pc=0x%08x (retV0=0x%08x)\n",
                                 fnGuestPc, endPc, retV0);
                    std::fflush(stderr);
                }
            }
            return retV0;
        }

        // ------------------------------------------------------------------
        // GameThread State (Only mutated from PS2 GameThread hooks!)
        // ------------------------------------------------------------------
        struct OriginalDatBackup
        {
            uint32_t datPtr = 0;
            uint32_t tm3Off = 0;
            uint32_t mdOff = 0;
            uint32_t spanStart = 0;
            uint32_t spanEnd = 0;
            std::vector<uint8_t> origSpanBytes; // original [spanStart..spanEnd) bytes for clean Gene restore
        };

        struct BoundMoveSlot
        {
            bool valid = false;
            uint16_t baseSkillId = 0;
            bool usesNativeMot = false;
            uint32_t motRdramAddr = 0;
            uint32_t motSize = 0;
            uint32_t seqRdramAddr = 0;
            uint32_t seqNormalRdramAddr = 0;
            uint32_t seqUnleashedRdramAddr = 0;
            std::string label;
        };

        struct BoundSlotMot
        {
            uint32_t motRdramAddr = 0;
            uint32_t motSize = 0;
            uint8_t flags = 0;
            std::string label;
        };

        struct SwappedActor
        {
            uint32_t objAddr = 0;
            uint32_t datPtr = 0;
            uint32_t origMdPtr = 0;
            uint32_t origTm3Ptr = 0;
            uint16_t objId = 0;
            int appliedModel = 0;
            bool isGameplayPlayer = false;
            bool isCutsceneEl = false;
        };

        // ------------------------------------------------------------------
        // Unified DLC Partition Header (64 bytes at base of DLC staging arena)
        // Lives in the 1.0 MB Protected PS2 Partition [0x01efb000..0x01ffb000),
        // completely outside God Hand's Heap 0/1/2/3 — or in ONE single unified
        // Heap 2 fallback block ONLY when loading a legacy pre-partition save state.
        // ------------------------------------------------------------------
        constexpr char kDlcHeaderMagic[8] = {'G', 'H', 'D', 'L', 'C', '0', '1', '\0'};
        struct DlcPartitionHeader
        {
            char magic[8];
            uint32_t modelId;
            uint32_t generation;
            uint32_t tm3Addr;
            uint32_t tm3Size;
            uint32_t mdAddr;
            uint32_t mdSize;
            uint32_t movesetBase;
            uint32_t movesetBytes;
            uint32_t rouletteTextBase;
            uint32_t totalBytes;
            uint32_t firstMotAddr;
            uint32_t firstSlotMotAddr;
            uint32_t reserved[2];
        };
        static_assert(sizeof(DlcPartitionHeader) == 64u, "DlcPartitionHeader must be 64 bytes");

        OriginalDatBackup g_plDatBackup;
        uint32_t g_dlcArenaBase = 0;           // Active DLC staging base (kDlcPartitionBase or fallback heap block)
        uint32_t g_dlcArenaCap = 0;
        bool g_dlcUsingProtected = false;
        int g_dlcStagedModel = -1;
        uint32_t g_dlcStagedGen = 0;
        uint32_t g_dlcTm3Addr = 0;
        uint32_t g_dlcMdAddr = 0;
        uint32_t g_dlcMdSize = 0;
        struct FallbackHeapBlock
        {
            uint32_t addr = 0;
            uint32_t size = 0;
            uint32_t ownerHeap = 0;
        };
        std::vector<FallbackHeapBlock> g_fallbackBlocks; // Legacy pre-partition save-state fallback blocks (freed via cHeap_free!)
        uint32_t g_stageErrLogCount = 0;
        uint64_t g_lastObservedSaveLoads = 0;
        int g_inSetupModel = 0;                // Re-entrancy guard: cModel_setupModel calls cModel_calcParts internally!
        int g_inHotSwap = 0;

        // Custom Dynamic Roulette Wheel (31 TIM2 plaques in core_usa.bin[0..30]
        // + 31 Bank 3 native font strings [0x30d1..0x30ef] inside the unified DLC Partition)
        // Supports Gene (0x00), GodlyHandMan (0x53 'S'), and Vex Demon Summoner (0x56 'V') seamlessly!
        bool g_origRouletteTm2Valid = false;
        std::array<std::array<uint8_t, kGodlyHandManRouletteTm2Size>, kGodlyHandManRouletteCount> g_origRouletteTm2{};
        std::array<uint32_t, kGodlyHandManRouletteCount> g_customRouletteMsgAddr{};
        int g_customRouletteMsgModel = 0;
        uint32_t g_rouletteTextBase = 0;
        uint32_t g_rouletteTextLogCount = 0;
        uint32_t g_cutsceneSetupDiagCount = 0;

        // Hot-swaps core_usa.bin[0..30] 128x64 8bpp TIM2 Roulette plaques in-place in RDRAM.
        // Uses TIM2 reserved pad byte +0x0f (0x00 Gene, 0x53 'S' GodlyHandMan, 0x56 'V' Vex) for O(1)
        // save-state-safe detection AND falls back directly to ISO core_usa.bin so even legacy
        // save states restore 100% pristine Gene Roulette plaques on switch!
        void SyncCustomRouletteTextures(uint8_t *rdram, int desiredModel)
        {
            if (!rdram)
                return;
            const uint32_t coreDat = ReadU32(rdram, kAddrCoreUsaDatPtr);
            if (!ValidRdram(coreDat, 0x130u))
                return;
            const uint32_t subCnt = ReadU32(rdram, coreDat);
            if (subCnt < 35u || subCnt > 64u)
                return;
            const uint32_t off0 = ReadU32(rdram, coreDat + 4u);
            if (off0 < 0x80u || !ValidRdram(coreDat + off0, kGodlyHandManRouletteTm2Size))
                return;
            if (std::memcmp(rdram + coreDat + off0, "TIM2", 4) != 0)
                return;

            const uint8_t wantSig = (desiredModel == static_cast<int>(CharacterModel::GodlyHandMan))
                                        ? kGodlyHandManRouletteTm2SigByte
                                        : ((desiredModel == static_cast<int>(CharacterModel::Summoner))
                                               ? kSummonerRouletteTm2SigByte
                                               : 0x00u);
            const uint8_t curSig = rdram[coreDat + off0 + 0x0fu];
            if (curSig == wantSig)
                return;

            // Capture exact Gene original 31 TIM2s on first encounter (when pristine Gene is loaded!)
            if (!g_origRouletteTm2Valid && curSig == 0x00u)
            {
                bool allOk = true;
                for (uint32_t i = 0; i < kGodlyHandManRouletteCount; ++i)
                {
                    const uint32_t offI = ReadU32(rdram, coreDat + 4u + i * 4u);
                    if (offI < 0x80u || !ValidRdram(coreDat + offI, kGodlyHandManRouletteTm2Size) ||
                        std::memcmp(rdram + coreDat + offI, "TIM2", 4) != 0)
                    {
                        allOk = false;
                        break;
                    }
                    std::memcpy(g_origRouletteTm2[i].data(), rdram + coreDat + offI, kGodlyHandManRouletteTm2Size);
                }
                if (allOk)
                    g_origRouletteTm2Valid = true;
            }

            if (wantSig == kGodlyHandManRouletteTm2SigByte ||
                wantSig == kSummonerRouletteTm2SigByte)
            {
                const bool isVex = (wantSig == kSummonerRouletteTm2SigByte);
                uint32_t patched = 0;
                for (uint32_t i = 0; i < kGodlyHandManRouletteCount; ++i)
                {
                    const uint32_t offI = ReadU32(rdram, coreDat + 4u + i * 4u);
                    const uint8_t *src = isVex ? GetSummonerRouletteTm2(i) : GetGodlyHandManRouletteTm2(i);
                    if (src && offI >= 0x80u && ValidRdram(coreDat + offI, kGodlyHandManRouletteTm2Size) &&
                        std::memcmp(rdram + coreDat + offI, "TIM2", 4) == 0)
                    {
                        std::memcpy(rdram + coreDat + offI, src, kGodlyHandManRouletteTm2Size);
                        ++patched;
                    }
                }
                std::fprintf(stderr, "[char-mod] roulette wheel TIM2s -> %s (%u/%u @ core_usa=0x%08x)\n",
                             isVex ? "Vex Summoner" : "Godly Hand Man",
                             patched, kGodlyHandManRouletteCount, coreDat);
                std::fflush(stderr);
            }
            else
            {
                // Fetch pristine Gene TIM2s straight from ISO if loaded from a custom save state!
                if (!g_origRouletteTm2Valid)
                {
                    bool isoOk = true;
                    for (uint32_t i = 0; i < kGodlyHandManRouletteCount; ++i)
                    {
                        if (!IsoModelGetOrigRouletteTm2(i, g_origRouletteTm2[i].data(), kGodlyHandManRouletteTm2Size))
                        {
                            isoOk = false;
                            break;
                        }
                    }
                    if (isoOk)
                        g_origRouletteTm2Valid = true;
                }
                if (g_origRouletteTm2Valid)
                {
                    uint32_t restored = 0;
                    for (uint32_t i = 0; i < kGodlyHandManRouletteCount; ++i)
                    {
                        const uint32_t offI = ReadU32(rdram, coreDat + 4u + i * 4u);
                        if (offI >= 0x80u && ValidRdram(coreDat + offI, kGodlyHandManRouletteTm2Size))
                        {
                            std::memcpy(rdram + coreDat + offI, g_origRouletteTm2[i].data(), kGodlyHandManRouletteTm2Size);
                            ++restored;
                        }
                    }
                    std::fprintf(stderr, "[char-mod] roulette wheel TIM2s -> Gene original restored (%u/%u @ core_usa=0x%08x)\n",
                                 restored, kGodlyHandManRouletteCount, coreDat);
                    std::fflush(stderr);
                }
            }
        }

        // Expanded moveset table: 11 slot IDs (0=Sq6, 1=Tri, 2=X, 3=Dn+Sq, 4=Dn+Tri, 5=Dn+X,
        // 6=Up+Tri, 7=Up+X, 8=Dash+Sq, 9=Dash+Tri, 10=Dash+X) * 6 steps
        BoundMoveSlot g_boundMoves[kMaxMoveSlotIds][6];
        int g_boundMovesModel = -1;
        uint32_t g_boundMovesDatPtr = 0;

        struct BoundCircleGag
        {
            bool valid = false;
            uint8_t kind = 0;
            uint32_t motRdramAddr = 0;
            uint32_t motSize = 0;
            std::string label;
        };
        constexpr int kMaxBoundCircleGags = 8;
        constexpr uint32_t kCircleStagingSize = 12288u;
        BoundCircleGag g_boundCircleGags[kMaxBoundCircleGags];
        int g_boundCircleGagCount = 0;
        // Double-buffered ping-pong staging so motion cross-fades & consecutive mash phases
        // never clobber the previous motion pointer or trigger same-pointer early-out!
        uint32_t g_circleStagingMotAddr[2] = {0u, 0u};
        uint32_t g_circleStagingFlip = 0u;
        uint32_t g_citizenCircleCycle = 0u;
        uint8_t g_lastCircleState2f5 = 0xffu;

        // Pending native MOT/SEQ override passed from HookComboStartNext/HookDashAttack -> HookPlayMotion
        bool g_pendingNativeMotActive = false;
        bool g_pendingZeroStartFrame = false;
        uint32_t g_pendingNativeMotObj = 0;
        uint32_t g_pendingNativeMotAddr = 0;
        uint32_t g_pendingNativeSeqAddr = 0;

        // GodlyHandMan full pl00.dat slot MOT overrides (locomotion, dodges, hit reactions, taunt, roulette, R2)
        std::unordered_map<uint16_t, BoundSlotMot> g_boundSlotMots;
        std::unordered_map<uint32_t, uint16_t> g_pl00MotAddrToSlot;
        uint32_t g_pl00MotIndexDatPtr = 0;
        uint32_t g_godly_hand_manSlotLogCount = 0;

        // Per-actor 2nd-order spring-damper 3-bone cape physics state for GodlyHandMan (b29, b30, b31 on chest b2)
        struct CapePhysState
        {
            bool init = false;
            int64_t lastStepNs = 0;
            float prevPos[3] = {0.0f, 0.0f, 0.0f};
            float prevFwd[3] = {0.0f, 0.0f, 1.0f};
            float prevSpeedFwd = 0.0f;
            float pitch[3] = {0.10f, 0.14f, 0.18f};
            float pitchVel[3] = {0.0f, 0.0f, 0.0f};
            float yaw[3] = {0.0f, 0.0f, 0.0f};
            float yawVel[3] = {0.0f, 0.0f, 0.0f};
            float roll[3] = {0.0f, 0.0f, 0.0f};
            float rollVel[3] = {0.0f, 0.0f, 0.0f};
            float phase = 0.0f;
        };
        std::unordered_map<uint32_t, CapePhysState> g_capeStates;
        uint32_t g_capeLogCount = 0;

        // ------------------------------------------------------------------
        // Vex (Demon Summoner) Allied Demon Engine & Joyful Combat Synergies
        // ------------------------------------------------------------------
        constexpr int kMaxAllyDemons = 2;
        constexpr int64_t kAllyLifetimeMs = 45000;
        constexpr int64_t kSummonCooldownMs = 3500;

        struct AllyDemon
        {
            uint32_t objAddr = 0;
            uint32_t kind = 0; // 0x221 Green, 0x220 Purple, 0x222 Red
            int64_t spawnMs = 0;
            int64_t expireMs = 0;
            uint32_t lastTarget = 0;
            bool hpBoosted = false;
            // Real Enemy Grab / Catch ("Spin-the-Stick" Hold) state on Allied Demons
            // Uses Capcom's exact paired victim animations (0x0023a300), SnapToGrabber (0x001299f0),
            // and root-motion pipeline (0x00157c18 + 0x0014f9f0 + 0x0014f928 + 0x00149eb8 + 0x0014a038)!
            uint32_t grabbedByEm = 0;
            int64_t grabStartMs = 0;
            int64_t grabUntilMs = 0;
            int64_t grabNextDmgMs = 0;
            int64_t grabCooldownUntilMs = 0;
            int64_t grabLastSeqHitMs = 0;
            int16_t grabberStartHp = 0;
            uint32_t grabCatchType = 0u;
            uint8_t grabberStartF5 = 0u;
            uint8_t grabCatchF4 = 1u;
            uint8_t grabCatchF5 = 0x08u;
            uint8_t grabProxyF6 = 1u;
            uint8_t grabPhase = 0u;        // 0 = initial hold/grab, 1 = finisher/slam/escape
            uint8_t grabFacingMode = 0u;
            uint8_t grabFlinchStep = 0u;
            int16_t grabStartMotIdx = -1;
            int16_t grabLoopMotIdx = -1;
            int16_t grabFinishMotIdx = -1;
            int16_t grabEscapeMotIdx = -1;
            float grabLocalX = 0.0f;
            float grabLocalZ = 0.90f;
            float grabYawOff = 0.0f;
            float grabGroundY = 0.0f;
            float grabSavedSpeed = 0.5f;
            bool grabAnimStarted = false;
            bool grabFallbackHold = false;
            bool solidDisabled = false;
        };

        struct AllyChildEntry
        {
            uint32_t objAddr = 0u;
            uint32_t customPwr = 0u;
            bool isVexFireball = false;
            bool giantOrb = false;
            int64_t spawnMs = 0;
            int64_t lastTrailMs = 0;
            uint32_t trailPulse = 0u;
        };

        std::array<AllyDemon, kMaxAllyDemons> g_allyDemons{};
        int g_allyDemonCount = 0;
        // Ring buffer of projectiles / fireballs / shockwaves (cOmbe/cOmWeapon) spawned by Allied Demons
        // OR launched by Vex so their delayed Move/DamageSetTeam calls flip to team=0 & ignore Vex!
        constexpr int kMaxAllyChildObjs = 32;
        std::array<AllyChildEntry, kMaxAllyChildObjs> g_allyChildObjs{};
        int g_allyChildObjHead = 0;
        int g_allyChildActiveCount = 0;
        uint32_t g_activeAllyDemon = 0;      // Non-zero ONLY inside HookEm00Move for an Ally Demon
        uint32_t g_allyHeldSuppressPlayMotion = 0u; // Non-zero ONLY when suppressing unwanted PlayMotion calls on a held ally
        uint32_t g_getplayerOverrideObj = 0u;       // Temporarily redirects Getplayer() -> caught allyEm inside func_0023a300!
        bool g_pairedMotPlayedOk = false;           // Set true inside HookPlayMotion when a valid mtb3 paired victim MOT starts
        bool g_hostileTargetsAlly = false;   // True ONLY inside HookEm00Move when a HOSTILE enemy targets an Ally Demon (keeps enemy team=1!)
        bool g_hostileHoldingAlly = false;   // True ONLY inside HookEm00Move when that HOSTILE is actively holding an Ally Demon
        uint32_t g_hostileTargetAllyAddr = 0u; // Which Allied Demon is currently being targeted by the active hostile in HookEm00Move
        float g_hostileRealDistToPl = 0.0f;  // True distance from the active hostile to Vex (used to block remote Circle prompts!)
        uint32_t g_allyProxyAddr = 0;        // 0x1800-byte Shadow-Target cPl proxy inside DLC Partition
        uint32_t g_summonSetParamAddr = 0;   // 0x800-byte SetParam scratch inside DLC Partition

        // Pending Vex real flying Demon Fireball launch (executed cleanly on apex frame inside HookEmManageMain)
        int64_t g_pendingVexFireballAtMs = 0;
        int g_pendingVexFireballCount = 0;
        uint32_t g_pendingVexFireballPwr = 36u;
        bool g_pendingVexFireballGiant = false;
        int64_t g_lastVexFireballQueueMs = 0;
        uint32_t g_vexFireballLogCount = 0u;
        uint32_t g_allyGrabLogCount = 0u;
        uint32_t g_allyGrabDiagLogCount = 0u;
        uint32_t g_circleBlockedLogCount = 0u;

        std::atomic<int> g_pendingSummonCmd{0};       // 1=Green, 2=Purple, 3=Red, 4=Auto/Cycle, -1=Dismiss
        std::atomic<int> g_selectedSummonTier{1};     // 1=Green, 2=Purple, 3=Red
        std::atomic<uint32_t> g_summonHudPacked{0u};  // Published every frame for Android HUD polling

        uint32_t g_queuedSummonKind = 0;     // Deferred kind waiting for async em20.dat load
        bool g_queuedSummonFree = false;
        int64_t g_summonCooldownUntilMs = 0;
        int64_t g_phantomCounterUntilMs = 0;
        int64_t g_recentCritFlashUntilMs = 0;
        int64_t g_recentSummonFlashUntilMs = 0;
        uint32_t g_vexLastHitEnemy = 0;
        int g_inSummonEntryEm = 0;
        int g_inAllyReleaseEm = 0;
        std::array<uint32_t, 8> g_dyingAllyAddrs{};
        int g_inSndBgmSanitize = 0;
        bool g_needSanitizeBgmAfterLoad = false;
        bool g_needSanitizeHeapsAfterLoad = false;
        uint32_t g_bgmSanitizeLogCount = 0u;
        uint32_t g_allySaveSkipLogCount = 0u;
        uint32_t g_summonActiveKind = 0u;    // Kind currently spawning inside EntryEm (0x220/0x221/0x222)
        struct SpilledHeapBlock
        {
            uint32_t addr = 0u;
            uint32_t ownerHeap = 0u;
            uint32_t size = 0u;
        };
        std::vector<SpilledHeapBlock> g_heap2SpilledBlocks; // Heap 2 allocs spilled into Heap 3 / Heap 1 / Heap 0 (freed on cHeap_reset(Heap2)!)
        std::vector<SpilledHeapBlock> g_heap3SpilledBlocks; // Heap 3 allocs spilled into Heap 1 / Heap 2 (freed on cHeap_reset(Heap3)!)
        int g_inHeapReset = 0;
        int g_inHeapSpill = 0;
        uint32_t g_heapSpillLogCount = 0u;

        uint32_t g_em20BufAddr = 0u;
        uint32_t g_em20OwnerHeap = 0u;
        uint32_t g_allyTm3Addr[3]{0u, 0u, 0u}; // Cloned & recolored Allied Demon TM3s (0=Purple 220, 1=Green 221, 2=Red 222)
        uint32_t g_allyTm3Size[3]{0u, 0u, 0u};
        uint32_t g_allyTm3Heap[3]{0u, 0u, 0u};
        bool g_needRestoreAlliesAfterLoad = false;
        int64_t g_vexLastHitMs = 0;
        float g_capeSurgeAmp = 0.0f;

        // Vex v2: Articulated Fist Curl (b26/b27), Mid-Combo 3D Demon Arm Transform (b28), & Fire Launch VFX!
        float g_vexCurlR = 0.0f;
        float g_vexCurlL = 0.0f;
        int64_t g_vexLastHandsStepNs = 0;
        int64_t g_vexFistPunchUntilMs = 0;
        int64_t g_vexOpenPalmUntilMs = 0;
        int64_t g_vexFireHitUntilMs = 0;
        bool g_vexFireHitIsLauncher = false;
        int64_t g_demonArmStartMs = 0;
        int64_t g_demonArmDurMs = 0;
        int g_demonArmSide = 0; // 0 = Right Arm (b08), 1 = Left Arm (b14)
        int g_inEspSpawn = 0;
        uint32_t g_allyDamageLogCount = 0u;
        uint32_t g_demonArmLogCount = 0u;

        inline void TriggerDemonArmTransform(int side, int64_t durationMs)
        {
            const int64_t now = NowMonoMs();
            g_demonArmStartMs = now;
            g_demonArmDurMs = std::clamp<int64_t>(durationMs, 260, 850);
            g_demonArmSide = (side != 0) ? 1 : 0;
            if (0.42f > g_capeSurgeAmp)
                g_capeSurgeAmp = 0.42f;
            if (g_demonArmLogCount < 24u)
            {
                ++g_demonArmLogCount;
                std::fprintf(stderr, "[char-mod] vex-demon-arm TRANSFORM: side=%s dur=%lldms\n",
                             g_demonArmSide == 0 ? "RIGHT(b08)" : "LEFT(b14)",
                             static_cast<long long>(g_demonArmDurMs));
                std::fflush(stderr);
            }
        }

        inline void ClearAllyTm3Cache()
        {
            for (int i = 0; i < 3; ++i)
            {
                g_allyTm3Addr[i] = 0u;
                g_allyTm3Size[i] = 0u;
                g_allyTm3Heap[i] = 0u;
            }
        }

        inline bool IsPinnedAllyTm3(uint32_t ptr)
        {
            if (ptr == 0u) return false;
            for (int i = 0; i < 3; ++i)
                if (g_allyTm3Addr[i] == ptr)
                    return true;
            return false;
        }

        // Non-blocking async em/em20.dat (0x220) + SE preloader state
        int g_em20LoadState = 0;             // 0=idle, 1=loading_dat, 2=loading_se, 3=ready
        uint32_t g_em20SlotPtr = 0;
        int g_em20SeIdx = 0;
        uint32_t g_summonLogCount = 0;

        inline bool IsAllyDemon(uint32_t objAddr)
        {
            if (objAddr == 0u || g_allyDemonCount <= 0)
                return false;
            for (int i = 0; i < g_allyDemonCount; ++i)
            {
                if (g_allyDemons[i].objAddr == objAddr)
                    return true;
            }
            return false;
        }

        struct ScopedAllyReleaseGuard
        {
            ScopedAllyReleaseGuard() { ++g_inAllyReleaseEm; }
            ~ScopedAllyReleaseGuard() { --g_inAllyReleaseEm; }
        };

        inline void TrackDyingAllyAddr(uint32_t emAddr)
        {
            if (emAddr == 0u)
                return;
            for (uint32_t a : g_dyingAllyAddrs)
            {
                if (a == emAddr)
                    return;
            }
            for (uint32_t &a : g_dyingAllyAddrs)
            {
                if (a == 0u)
                {
                    a = emAddr;
                    return;
                }
            }
            g_dyingAllyAddrs[0] = emAddr;
        }

        inline bool IsDyingAllyAddr(uint32_t emAddr)
        {
            if (emAddr == 0u)
                return false;
            for (uint32_t a : g_dyingAllyAddrs)
            {
                if (a == emAddr)
                    return true;
            }
            return false;
        }

        inline bool ConsumeDyingAllyAddr(uint32_t emAddr)
        {
            if (emAddr == 0u)
                return false;
            for (uint32_t &a : g_dyingAllyAddrs)
            {
                if (a == emAddr)
                {
                    a = 0u;
                    return true;
                }
            }
            return false;
        }

        inline AllyDemon *FindAllyDemonEntry(uint32_t objAddr)
        {
            if (objAddr == 0u || g_allyDemonCount <= 0)
                return nullptr;
            for (int i = 0; i < g_allyDemonCount; ++i)
            {
                if (g_allyDemons[i].objAddr == objAddr)
                    return &g_allyDemons[i];
            }
            return nullptr;
        }

        inline AllyDemon *FindAllyGrabbedBy(uint32_t grabberEm)
        {
            if (grabberEm == 0u || g_allyDemonCount <= 0)
                return nullptr;
            for (int i = 0; i < g_allyDemonCount; ++i)
            {
                if (g_allyDemons[i].grabbedByEm == grabberEm)
                    return &g_allyDemons[i];
            }
            return nullptr;
        }

        inline void RecountAllyChildren()
        {
            int c = 0;
            for (int i = 0; i < kMaxAllyChildObjs; ++i)
                if (g_allyChildObjs[i].objAddr != 0u)
                    ++c;
            g_allyChildActiveCount = c;
        }

        inline void TrackAllyChildObj(uint32_t objAddr, bool isVexFireball = false, uint32_t customPwr = 0u, bool giantOrb = false)
        {
            if (objAddr == 0u)
                return;
            const int64_t now = NowMonoMs();
            for (int i = 0; i < kMaxAllyChildObjs; ++i)
            {
                if (g_allyChildObjs[i].objAddr == objAddr)
                {
                    g_allyChildObjs[i].isVexFireball = isVexFireball;
                    g_allyChildObjs[i].customPwr = customPwr;
                    g_allyChildObjs[i].giantOrb = giantOrb;
                    g_allyChildObjs[i].spawnMs = now;
                    g_allyChildObjs[i].lastTrailMs = 0;
                    g_allyChildObjs[i].trailPulse = 0u;
                    return;
                }
            }
            g_allyChildObjs[g_allyChildObjHead] = AllyChildEntry{objAddr, customPwr, isVexFireball, giantOrb, now, 0, 0u};
            g_allyChildObjHead = (g_allyChildObjHead + 1) % kMaxAllyChildObjs;
            RecountAllyChildren();
        }

        inline void UntrackAllyChildObj(uint32_t objAddr)
        {
            if (objAddr == 0u)
                return;
            bool changed = false;
            for (int i = 0; i < kMaxAllyChildObjs; ++i)
            {
                if (g_allyChildObjs[i].objAddr == objAddr)
                {
                    g_allyChildObjs[i] = AllyChildEntry{};
                    changed = true;
                }
            }
            if (changed)
                RecountAllyChildren();
        }

        inline void PruneExpiredAllyChildren(int64_t now)
        {
            if (g_allyChildActiveCount <= 0)
                return;
            bool changed = false;
            for (int i = 0; i < kMaxAllyChildObjs; ++i)
            {
                if (g_allyChildObjs[i].objAddr != 0u && (now - g_allyChildObjs[i].spawnMs) > 6500)
                {
                    g_allyChildObjs[i] = AllyChildEntry{};
                    changed = true;
                }
            }
            if (changed)
                RecountAllyChildren();
        }

        inline const AllyChildEntry *FindAllyChildObj(uint32_t objAddr)
        {
            if (objAddr == 0u || g_allyChildActiveCount <= 0)
                return nullptr;
            for (int i = 0; i < kMaxAllyChildObjs; ++i)
            {
                if (g_allyChildObjs[i].objAddr == objAddr)
                    return &g_allyChildObjs[i];
            }
            return nullptr;
        }

        inline bool IsAllyChildObj(uint32_t objAddr)
        {
            return FindAllyChildObj(objAddr) != nullptr;
        }

        inline bool IsVexFireballObj(uint32_t objAddr)
        {
            const AllyChildEntry *e = FindAllyChildObj(objAddr);
            return e != nullptr && e->isVexFireball;
        }

        inline bool IsAllyOrAllyChild(uint32_t objAddr)
        {
            return IsAllyDemon(objAddr) || IsAllyChildObj(objAddr);
        }

        inline void QueueVexDemonFireball(int count, uint32_t pwr, bool giantCenter, int64_t delayMs)
        {
            const int64_t now = NowMonoMs();
            g_pendingVexFireballAtMs = now + delayMs;
            g_pendingVexFireballCount = std::clamp(count, 1, 3);
            g_pendingVexFireballPwr = pwr;
            g_pendingVexFireballGiant = giantCenter;
        }

        inline void TriggerCapeSurge(float amp)
        {
            if (amp > g_capeSurgeAmp)
                g_capeSurgeAmp = std::min(1.0f, amp);
        }

        inline uint32_t TierToDemonKind(int tier)
        {
            if (tier == 2) return kDemonKindPurple;
            if (tier == 3) return kDemonKindRed;
            return kDemonKindGreen;
        }

        inline const char *DemonKindName(uint32_t kind)
        {
            if (kind == kDemonKindPurple) return "Purple Demon (Claw)";
            if (kind == kDemonKindRed) return "Red Demon (Brute)";
            return "Green Demon (Imp)";
        }

        void UpdateSummonHudStatus()
        {
            const int64_t now = NowMonoMs();
            uint32_t cdDeci = 0u;
            if (g_summonCooldownUntilMs > now)
            {
                const int64_t remMs = g_summonCooldownUntilMs - now;
                cdDeci = static_cast<uint32_t>(std::min<int64_t>(255, (remMs + 99) / 100));
            }
            uint32_t packed = (static_cast<uint32_t>(std::clamp(g_allyDemonCount, 0, 15)) & 0xfu) |
                              ((static_cast<uint32_t>(kMaxAllyDemons) & 0xfu) << 4u) |
                              ((cdDeci & 0xffu) << 8u) |
                              ((static_cast<uint32_t>(std::clamp(g_selectedSummonTier.load(std::memory_order_relaxed), 1, 3)) & 0xfu) << 16u);
            if (g_em20LoadState == 1 || g_em20LoadState == 2)
                packed |= (1u << 20u);
            if (now < g_phantomCounterUntilMs)
                packed |= (1u << 21u);
            if (now < g_recentCritFlashUntilMs)
                packed |= (1u << 22u);
            if (now < g_recentSummonFlashUntilMs)
                packed |= (1u << 23u);
            g_summonHudPacked.store(packed, std::memory_order_release);
        }

        void ResetSummonerTransientState(bool resetEm20Preload)
        {
            g_allyDemonCount = 0;
            g_allyChildObjs.fill(AllyChildEntry{});
            g_allyChildObjHead = 0;
            g_allyChildActiveCount = 0;
            g_activeAllyDemon = 0u;
            g_allyHeldSuppressPlayMotion = 0u;
            g_getplayerOverrideObj = 0u;
            g_pairedMotPlayedOk = false;
            g_hostileTargetsAlly = false;
            g_hostileHoldingAlly = false;
            g_hostileTargetAllyAddr = 0u;
            g_hostileRealDistToPl = 0.0f;
            g_pendingVexFireballAtMs = 0;
            g_pendingVexFireballCount = 0;
            g_pendingVexFireballPwr = 36u;
            g_pendingVexFireballGiant = false;
            g_queuedSummonKind = 0u;
            g_queuedSummonFree = false;
            g_vexLastHitEnemy = 0u;
            g_vexLastHitMs = 0;
            g_phantomCounterUntilMs = 0;
            g_recentCritFlashUntilMs = 0;
            g_recentSummonFlashUntilMs = 0;
            g_capeSurgeAmp = 0.0f;
            g_vexCurlR = 0.0f;
            g_vexCurlL = 0.0f;
            g_vexFistPunchUntilMs = 0;
            g_vexOpenPalmUntilMs = 0;
            g_vexFireHitUntilMs = 0;
            g_vexFireHitIsLauncher = false;
            g_demonArmStartMs = 0;
            g_demonArmDurMs = 0;
            if (resetEm20Preload)
            {
                g_em20LoadState = 0;
                g_em20SlotPtr = 0u;
                g_em20SeIdx = 0;
                ClearAllyTm3Cache();
            }
            UpdateSummonHudStatus();
        }

        // Persistent, exception-immune Allied Demon hiding from cEmManage's active list (0x005869f0/+0x508).
        // CRITICAL (binary-verified SLUS_215.03):
        //   Stage gate / wave scripts (e.g. r405::ctrlEmSet -> chekcEmNum, checkGateOpen, and all 80 stage
        //   .rel scripts) run on separate PS2 EE kernel threads via cTaskWork_step (WakeupThread+SleepThread),
        //   which throws libgodhand.so's EeDispatcherTransfer C++ exception and unwinds any C++ stack RAII
        //   guard BEFORE the stage coroutine executes!
        //   Keeping the hidden state persistently (not torn down by C++ exception unwind!) across RoomMove,
        //   post-EmManageMain (ColiseumBattle, cOm doors/barriers, cScenario_move, and all cTaskWork EE threads),
        //   and restoring cleanly at Trans_0x15fba8 (before VSync/QuickSave) and HookEmManageMain guarantees
        //   stage progression gates NEVER count Allied Demons while preserving mid-scope EntryEm/ReleaseEm!
        struct AllyEmListHideState
        {
            static constexpr int kMaxHidden = kMaxAllyDemons + 4;
            bool active = false;
            uint8_t *lastRdram = nullptr;
            uint32_t savedNodes[kMaxHidden]{};
            uint32_t savedPtrs[kMaxHidden]{};
            int savedCount = 0;
        };
        AllyEmListHideState g_allyListHide{};

        bool CheckAndHandleSaveStateLoad(uint8_t *rdram);

        // Recognizes an Allied Demon still sitting in cEmManage after leaving g_allyDemons
        // (e.g., if cEmManage_ReleaseEm deferred or failed while heap/obj lock was set, or
        // a dying ally survived with hp<=0). Vanilla hostile demons NEVER use our recolored
        // g_allyTm3Addr[] or our em+0x616u==1 overhead-HP-bar-hidden marker.
        inline bool IsOrphanedAllyDemon(const uint8_t *rdram, uint32_t em)
        {
            if (!rdram || em == 0u || IsAllyDemon(em) || !ValidRdram(em, 0x620u))
                return false;
            if (ReadU16(rdram, em + 0x2feu) != kDemonObjIdEm20)
                return false;
            if (IsDyingAllyAddr(em))
                return true;
            const uint32_t tm3 = ReadU32(rdram, em + 0x284u);
            if (IsPinnedAllyTm3(tm3))
                return true;
            return false;
        }

        void HideAlliesFromEmList(uint8_t *rdram)
        {
            CheckAndHandleSaveStateLoad(rdram);
            if (!rdram || !ValidRdram(kAddrEmManage, 0x510u))
                return;
            const bool haveAnyTracked = (g_allyDemonCount > 0);
            bool haveDying = false;
            for (uint32_t a : g_dyingAllyAddrs)
                if (a != 0u) { haveDying = true; break; }
            if (!haveAnyTracked && !haveDying &&
                g_desiredModel.load(std::memory_order_relaxed) != static_cast<int>(CharacterModel::Summoner))
                return;
            g_allyListHide.lastRdram = rdram;
            int newlyHidden = 0;
            uint32_t node = ReadU32(rdram, kAddrEmManage + 0x500u);
            for (int guard = 0; guard < 128 && ValidRdram(node, 0x14u); ++guard)
            {
                const uint32_t em = ReadU32(rdram, node + 0x08u);
                if (em != 0u && (IsAllyDemon(em) || IsOrphanedAllyDemon(rdram, em)))
                {
                    bool alreadySaved = false;
                    for (int i = 0; i < g_allyListHide.savedCount; ++i)
                    {
                        if (g_allyListHide.savedNodes[i] == node && g_allyListHide.savedPtrs[i] == em)
                        {
                            alreadySaved = true;
                            break;
                        }
                    }
                    if (!alreadySaved && g_allyListHide.savedCount < AllyEmListHideState::kMaxHidden)
                    {
                        g_allyListHide.savedNodes[g_allyListHide.savedCount] = node;
                        g_allyListHide.savedPtrs[g_allyListHide.savedCount] = em;
                        ++g_allyListHide.savedCount;
                    }
                    WriteU32(rdram, node + 0x08u, 0u);
                    ++newlyHidden;
                }
                node = ReadU32(rdram, node + 0x04u);
            }
            if (newlyHidden > 0)
            {
                const uint32_t curTotal = ReadU32(rdram, kAddrEmManage + 0x508u);
                const uint32_t adj = (curTotal >= static_cast<uint32_t>(newlyHidden))
                                         ? (curTotal - static_cast<uint32_t>(newlyHidden))
                                         : 0u;
                WriteU32(rdram, kAddrEmManage + 0x508u, adj);
                g_allyListHide.active = true;
            }
        }

        void RestoreAlliesToEmList(uint8_t *rdram)
        {
            if (rdram)
                CheckAndHandleSaveStateLoad(rdram);
            if (!g_allyListHide.active)
                return;
            uint8_t *mem = rdram ? rdram : g_allyListHide.lastRdram;
            g_allyListHide.active = false;
            const int count = g_allyListHide.savedCount;
            g_allyListHide.savedCount = 0;
            if (!mem || count <= 0 || !ValidRdram(kAddrEmManage, 0x510u))
                return;
            uint32_t restored = 0u;
            for (int i = 0; i < count; ++i)
            {
                const uint32_t node = g_allyListHide.savedNodes[i];
                const uint32_t em = g_allyListHide.savedPtrs[i];
                if (em != 0u && (IsAllyDemon(em) || IsOrphanedAllyDemon(mem, em)) && ValidRdram(node, 0x14u) &&
                    ReadU8(mem, node + 0x10u) != 0u && ReadU32(mem, node + 0x08u) == 0u)
                {
                    WriteU32(mem, node + 0x08u, em);
                    ++restored;
                }
            }
            if (restored > 0u)
            {
                const uint32_t curTotal = ReadU32(mem, kAddrEmManage + 0x508u);
                WriteU32(mem, kAddrEmManage + 0x508u, curTotal + restored);
            }
        }

        void RestoreActiveAllyHideScope()
        {
            RestoreAlliesToEmList(g_allyListHide.lastRdram);
        }

        // Nestable RAII wrapper for synchronous leaf functions (e.g. GetTargetNear, CountLiveByKind,
        // DarkWorldUpdate, ColiseumBattle_CountLiveEnemies) that never switch EE threads.
        struct ScopedHideAlliesFromEmList
        {
            uint8_t *rdram = nullptr;
            bool isOwner = false;

            explicit ScopedHideAlliesFromEmList(uint8_t *r) : rdram(r)
            {
                if (!rdram || g_allyDemonCount <= 0 || g_allyListHide.active)
                    return;
                HideAlliesFromEmList(rdram);
                isOwner = g_allyListHide.active;
            }

            ~ScopedHideAlliesFromEmList()
            {
                if (isOwner)
                    RestoreAlliesToEmList(rdram);
            }
        };

        // Tracked swapped actors (gameplay player + any cutscene Gene actors)
        constexpr int kMaxSwappedActors = 8;
        SwappedActor g_swappedActors[kMaxSwappedActors];
        int g_swappedActorCount = 0;

        uint32_t g_moveLogCount = 0;
        uint32_t g_circleLogCount = 0;
        uint32_t g_cutsceneLogCount = 0;
        bool g_loggedInitialBootState = false;

        inline bool IsCoatObjId(uint16_t id)
        {
            return id == 0x0101u || id == 0x0103u || id == 0x0106u ||
                   id == 0x0108u || id == 0x010au || id == 0x0112u;
        }

        // Cutscene Gene body models (el/el00, el05, el90, el93, el96, elf0, elf2, elf6)
        inline bool IsCutsceneGeneBodyObjId(uint16_t id)
        {
            return id == 0x0600u || id == 0x0605u ||
                   id == 0x0690u || id == 0x0693u || id == 0x0696u ||
                   id == 0x06f0u || id == 0x06f2u || id == 0x06f6u;
        }

        // Cutscene Gene detached head, high-detail hands, and coat-tail attachments
        // (hidden ONLY when a cutscene Gene body is actively swapped to a DLC character!)
        inline bool IsCutsceneGeneAddonObjId(uint16_t id)
        {
            return id == 0x0601u || id == 0x0602u || id == 0x0603u ||
                   id == 0x0606u || id == 0x0607u ||
                   id == 0x0691u || id == 0x0692u || id == 0x0694u ||
                   id == 0x0695u || id == 0x0697u || id == 0x0698u ||
                   id == 0x069au || id == 0x069bu || id == 0x069cu ||
                   id == 0x06f1u || id == 0x06f3u || id == 0x06f7u;
        }

        // Detects Gene's cutscene detached head/hair SCR (el01/el06: z_Eyl01 + z_11 + polymsh)
        // as an extra safety net in case an event binds el01/el06 under an unexpected objId.
        bool IsCutsceneGeneHeadScr(const uint8_t *rdram, uint32_t mdPtr)
        {
            if (!ValidRdram(mdPtr, 0x30u) || std::memcmp(rdram + mdPtr, "scr\0", 4) != 0)
                return false;
            const uint16_t count = ReadU16(rdram, mdPtr + 8u);
            if (count < 14u || count > 24u)
                return false;
            bool hasEyl = false, hasZ11 = false, hasEyeR = false;
            for (uint16_t i = 0; i < count; ++i)
            {
                const uint32_t nOff = ReadU32(rdram, mdPtr + 0x10u + i * 4u);
                if (!ValidRdram(mdPtr + nOff, 0x14u))
                    continue;
                const char *nm = reinterpret_cast<const char *>(rdram + mdPtr + nOff + 8u);
                if (std::strncmp(nm, "z_Eyl01", 7) == 0) hasEyl = true;
                else if (std::strncmp(nm, "z_11", 4) == 0) hasZ11 = true;
                else if (std::strncmp(nm, "eye_R", 5) == 0) hasEyeR = true;
            }
            return hasEyl && hasZ11 && hasEyeR;
        }

        // Returns true if the Protected 1.0 MB PS2 DLC Partition [0x01efb000..0x01ffb000) is active
        // (Heap 2 at 0x00754220 was trimmed by HookArenaInit from 0x00e3b000 to 0x00d3b000).
        // Note: heapStruct+0x00 is the live free-list head (advances as blocks are allocated);
        // heapStruct+0x04 is the constant total arena size written by Arena_init_0x2a9498.
        inline bool IsProtectedDlcPartitionActive(const uint8_t *rdram)
        {
            if (!rdram)
                return false;
            const uint32_t head = ReadU32(rdram, kAddrHeap2Struct + 0x00u);
            const uint32_t size = ReadU32(rdram, kAddrHeap2Struct + 0x04u);
            return size == kHeap2TrimmedSize &&
                   (head == 0u || (head >= kHeap2Base && head < kDlcPartitionBase));
        }

        // O(1) validation that the active DLC staging partition in PS2 RDRAM holds an intact,
        // uncorrupted package for `modelId` (catches Quick Loads & legacy Heap 2 resets instantly!).
        bool IsDlcPackageLiveFor(const uint8_t *rdram, int modelId)
        {
            if (!rdram || modelId <= 0 || g_dlcStagedModel != modelId ||
                g_dlcArenaBase == 0u || !ValidRdram(g_dlcArenaBase, sizeof(DlcPartitionHeader)))
                return false;
            // If Protected Partition is now active, upgrade away from any legacy Heap 2 fallback!
            if (IsProtectedDlcPartitionActive(rdram) && !g_dlcUsingProtected)
                return false;
            DlcPartitionHeader hdr{};
            std::memcpy(&hdr, rdram + g_dlcArenaBase, sizeof(hdr));
            if (std::memcmp(hdr.magic, kDlcHeaderMagic, 8u) != 0)
                return false;
            if (hdr.modelId != static_cast<uint32_t>(modelId) || hdr.generation != g_dlcStagedGen)
                return false;
            if (!ValidRdram(hdr.mdAddr, 0x20u) || std::memcmp(rdram + hdr.mdAddr, "scr\0", 4) != 0)
                return false;
            if (!ValidRdram(hdr.tm3Addr, 0x20u))
                return false;
            if (hdr.firstMotAddr != 0u &&
                (!ValidRdram(hdr.firstMotAddr, 8u) || std::memcmp(rdram + hdr.firstMotAddr, "mtb3", 4) != 0))
                return false;
            if (hdr.firstSlotMotAddr != 0u &&
                (!ValidRdram(hdr.firstSlotMotAddr, 8u) || std::memcmp(rdram + hdr.firstSlotMotAddr, "mtb3", 4) != 0))
                return false;
            return true;
        }

        // Detects whether `mdPtr` (scr\0) is Gene's original player model (any outfit pl00/pl02..pl11)
        // vs Azel enemy (em7e has GHA_01 instead of GH_00) or other NPCs/enemies.
        bool IsOriginalGeneScr(const uint8_t *rdram, uint32_t mdPtr)
        {
            if (!ValidRdram(mdPtr, 0x30u))
                return false;
            if (std::memcmp(rdram + mdPtr, "scr\0", 4) != 0)
                return false;
            const uint16_t count = ReadU16(rdram, mdPtr + 8u);
            if (count < 16u || count > 36u)
                return false;
            bool hasGh00 = false;
            bool hasGha01 = false;
            bool hasHd00 = false;
            bool hasRh00 = false;
            for (uint16_t i = 0; i < count; ++i)
            {
                const uint32_t nOff = ReadU32(rdram, mdPtr + 0x10u + i * 4u);
                if (!ValidRdram(mdPtr + nOff, 0x14u))
                    continue;
                const char *nm = reinterpret_cast<const char *>(rdram + mdPtr + nOff + 8u);
                if (std::strncmp(nm, "GH_00", 5) == 0) hasGh00 = true;
                else if (std::strncmp(nm, "GHA_01", 6) == 0) hasGha01 = true;
                else if (std::strncmp(nm, "HD_00", 5) == 0) hasHd00 = true;
                else if (std::strncmp(nm, "RH_00", 5) == 0) hasRh00 = true;
            }
            // Gene's costumes (pl00..pl11) have GH_00 + HD_00 + RH_00, whereas Azel enemy has GHA_01
            return hasGh00 && hasHd00 && hasRh00 && !hasGha01;
        }

        // Validates that `datPtr` is a plXX.dat archive (600..640 slots, slot 0 = TM3, slot 1 = MD, slot 2 = TXE).
        bool InspectPlDatSpan(const uint8_t *rdram, uint32_t datPtr,
                              uint32_t &outTm3Off, uint32_t &outMdOff,
                              uint32_t &outSpanStart, uint32_t &outSpanEnd)
        {
            if (!ValidRdram(datPtr, 0x2000u))
                return false;
            const uint32_t count = ReadU32(rdram, datPtr);
            if (count < 500u || count > 700u)
                return false;
            const uint32_t o0 = ReadU32(rdram, datPtr + 4u);
            const uint32_t o1 = ReadU32(rdram, datPtr + 8u);
            const uint32_t o2 = ReadU32(rdram, datPtr + 12u);
            if (o0 < 0x1000u || o1 <= o0 || o2 <= o1)
                return false;
            if ((o2 - o0) < 0x40000u || (o2 - o0) > 0x100000u)
                return false;
            if (!ValidRdram(datPtr + o0, o2 - o0))
                return false;
            outTm3Off = o0;
            outMdOff = o1;
            outSpanStart = o0;
            outSpanEnd = o2;
            return true;
        }

        void ClearBoundMoves()
        {
            for (int c = 0; c < kMaxMoveSlotIds; ++c)
                for (int s = 0; s < 6; ++s)
                    g_boundMoves[c][s] = BoundMoveSlot{};
            for (int i = 0; i < kMaxBoundCircleGags; ++i)
                g_boundCircleGags[i] = BoundCircleGag{};
            g_boundCircleGagCount = 0;
            g_circleStagingMotAddr[0] = 0u;
            g_circleStagingMotAddr[1] = 0u;
            g_circleStagingFlip = 0u;
            g_boundSlotMots.clear();
            g_boundMovesModel = -1;
            g_boundMovesDatPtr = 0;
        }

        // Indexes all original "mtb3" pointers inside plXX.dat once per datPtr so HookPlayMotion
        // can cleanly substitute GodlyHandMan's non-combo animations (idle/walk/run/dodges/roulette/R2)
        // in O(1) while preserving 100% of Capcom's original SEQ\0 logic!
        void BuildPl00MotSlotIndex(const uint8_t *rdram, uint32_t datPtr)
        {
            if (g_pl00MotIndexDatPtr == datPtr && !g_pl00MotAddrToSlot.empty())
                return;
            g_pl00MotAddrToSlot.clear();
            g_pl00MotIndexDatPtr = 0u;
            if (!ValidRdram(datPtr, 0x2000u))
                return;
            const uint32_t count = ReadU32(rdram, datPtr);
            if (count < 500u || count > 700u)
                return;
            for (uint32_t s = 3u; s < count; ++s)
            {
                const uint32_t off = ReadU32(rdram, datPtr + 4u + s * 4u);
                if (off < 0x1000u || off > 0x01000000u)
                    continue;
                const uint32_t addr = datPtr + off;
                if (ValidRdram(addr, 8u) && std::memcmp(rdram + addr, "mtb3", 4) == 0)
                {
                    g_pl00MotAddrToSlot[addr] = static_cast<uint16_t>(s);
                }
            }
            g_pl00MotIndexDatPtr = datPtr;
        }

        // Column-major 4x4 matrix math matching Sony PS2 sceVu0MulMatrix (col 3 = translation)
        void MatMulColMajor(const float A[16], const float B[16], float Out[16])
        {
            float tmp[16];
            for (int col = 0; col < 4; ++col)
            {
                for (int row = 0; row < 4; ++row)
                {
                    tmp[col * 4 + row] =
                        A[0 * 4 + row] * B[col * 4 + 0] +
                        A[1 * 4 + row] * B[col * 4 + 1] +
                        A[2 * 4 + row] * B[col * 4 + 2] +
                        A[3 * 4 + row] * B[col * 4 + 3];
                }
            }
            std::memcpy(Out, tmp, sizeof(tmp));
        }

        void MatTransColMajor(float x, float y, float z, float Out[16])
        {
            std::memset(Out, 0, 16 * sizeof(float));
            Out[0] = 1.0f; Out[5] = 1.0f; Out[10] = 1.0f; Out[15] = 1.0f;
            Out[12] = x; Out[13] = y; Out[14] = z;
        }

        // R = Rz(rz) * Ry(ry) * Rx(rx) in column-major PS2 space (+X left, +Y up, +Z front)
        void MatEulerXYZColMajor(float rx, float ry, float rz, float Out[16])
        {
            const float cx = std::cos(rx), sx = std::sin(rx);
            const float cy = std::cos(ry), sy = std::sin(ry);
            const float cz = std::cos(rz), sz = std::sin(rz);
            std::memset(Out, 0, 16 * sizeof(float));
            // col 0
            Out[0] = cy * cz;
            Out[1] = cy * sz;
            Out[2] = -sy;
            // col 1
            Out[4] = sx * sy * cz - cx * sz;
            Out[5] = sx * sy * sz + cx * cz;
            Out[6] = sx * cy;
            // col 2
            Out[8] = cx * sy * cz + sx * sz;
            Out[9] = cx * sy * sz - sx * cz;
            Out[10] = cx * cy;
            // col 3
            Out[15] = 1.0f;
        }

        // Updates dynamic 3-bone cape/cloak physics (b29, b30, b31 on Chest b2) right after cModel_calcParts.
        // Decouples b29..b31 from pl00's parent=4 (Head) and attaches them to Chest (b2) with
        // critically-damped 2nd-order spring lag, clamped strictly backward (+rx) to prevent any
        // torso/leg/arm clipping in both gameplay and cutscenes!
        // Supports GodlyHandMan (id=9) and Vex Demon Summoner (id=10, with live demonic Cape Surge impulses!).
        void UpdateDynamicCapePhysics(uint8_t *rdram, uint32_t objAddr, int modelId)
        {
            if (!ValidRdram(objAddr, 0x2c0u))
                return;
            const uint8_t boneCount = ReadU8(rdram, objAddr + 0x2b4u);
            if (boneCount < 32u)
                return;
            uint32_t partB2 = 0u;
            uint32_t partB17 = 0u;
            uint32_t partCape[3] = {0u, 0u, 0u};
            // Primary: exact cParts* pointer array at obj+0x278 (same exact table cModel_Trans @ 0x14d9b0 reads!)
            const uint32_t partsArr = ReadU32(rdram, objAddr + 0x278u);
            if (ValidRdram(partsArr, 32u * 4u))
            {
                partB2      = ReadU32(rdram, partsArr + 2u * 4u);
                partB17     = ReadU32(rdram, partsArr + 17u * 4u);
                partCape[0] = ReadU32(rdram, partsArr + 29u * 4u);
                partCape[1] = ReadU32(rdram, partsArr + 30u * 4u);
                partCape[2] = ReadU32(rdram, partsArr + 31u * 4u);
            }
            if (!ValidRdram(partB2, 0xc0u) || !ValidRdram(partCape[0], 0xc0u) ||
                !ValidRdram(partCape[1], 0xc0u) || !ValidRdram(partCape[2], 0xc0u))
            {
                // Fallback: walk singly-linked cParts list at obj+0x144
                uint32_t part = ReadU32(rdram, objAddr + 0x144u);
                for (uint32_t idx = 0u; idx < boneCount && ValidRdram(part, 0x158u); ++idx)
                {
                    if (idx == 2u) partB2 = part;
                    else if (idx == 17u) partB17 = part;
                    else if (idx >= 29u && idx <= 31u) partCape[idx - 29u] = part;
                    part = ReadU32(rdram, part + 0x144u);
                }
            }
            if (!ValidRdram(partB2, 0xc0u) || !ValidRdram(partCape[0], 0xc0u) ||
                !ValidRdram(partCape[1], 0xc0u) || !ValidRdram(partCape[2], 0xc0u))
                return;

            float mB2[16];
            std::memcpy(mB2, rdram + partB2 + 0x80u, sizeof(mB2));
            for (float v : mB2)
                if (!std::isfinite(v))
                    return;

            const bool isVex = (modelId == static_cast<int>(CharacterModel::Summoner));

            // Chest world position and local basis vectors (column-major!)
            const float curPos[3] = {mB2[12], mB2[13], mB2[14]};
            const float col0[3] = {mB2[0], mB2[1], mB2[2]};   // local +X (left)
            const float col1[3] = {mB2[4], mB2[5], mB2[6]};   // local +Y (up)
            const float col2[3] = {mB2[8], mB2[9], mB2[10]};  // local +Z (front)

            // Frame-rate-independent dt (30 FPS div=2 -> 1/30s, 60 FPS div=1 -> 1/60s)
            // Guard against multi-pass draws (e.g. shadow + main pass in one frame) so the
            // spring ODE steps strictly once per game frame while matrices are ALWAYS written!
            const uint8_t frameDiv = ReadU8(rdram, 0x00747a09u);
            const float dt = (frameDiv == 1u) ? (1.0f / 60.0f) : (1.0f / 30.0f);
            const int64_t nowNs = std::chrono::duration_cast<std::chrono::nanoseconds>(
                                      std::chrono::steady_clock::now().time_since_epoch())
                                      .count();

            CapePhysState &st = g_capeStates[objAddr];
            const bool shouldStep = (!st.init) || ((nowNs - st.lastStepNs) >= 8000000LL);
            const float l0 = std::max(0.01f, std::sqrt(col0[0]*col0[0] + col0[1]*col0[1] + col0[2]*col0[2]));
            const float l1 = std::max(0.01f, std::sqrt(col1[0]*col1[0] + col1[1]*col1[1] + col1[2]*col1[2]));
            const float l2 = std::max(0.01f, std::sqrt(col2[0]*col2[0] + col2[1]*col2[1] + col2[2]*col2[2]));

            if (shouldStep)
            {
                st.lastStepNs = nowNs;
                float vx = 0.0f, vy = 0.0f, vz = 0.0f;
                float dYawRate = 0.0f;
                if (!st.init)
                {
                    st.init = true;
                    std::memcpy(st.prevPos, curPos, sizeof(curPos));
                    std::memcpy(st.prevFwd, col2, sizeof(col2));
                }
                else
                {
                    const float dx = curPos[0] - st.prevPos[0];
                    const float dy = curPos[1] - st.prevPos[1];
                    const float dz = curPos[2] - st.prevPos[2];
                    const float distSq = dx * dx + dy * dy + dz * dz;
                    if (distSq > 2.25f) // Teleport / cutscene camera cut -> reset smoothly
                    {
                        st.prevSpeedFwd = 0.0f;
                        st.pitch[0] = 0.10f; st.pitch[1] = 0.14f; st.pitch[2] = 0.18f;
                        st.pitchVel[0] = st.pitchVel[1] = st.pitchVel[2] = 0.0f;
                        st.yaw[0] = st.yaw[1] = st.yaw[2] = 0.0f;
                        st.yawVel[0] = st.yawVel[1] = st.yawVel[2] = 0.0f;
                        st.roll[0] = st.roll[1] = st.roll[2] = 0.0f;
                        st.rollVel[0] = st.rollVel[1] = st.rollVel[2] = 0.0f;
                    }
                    else
                    {
                        vx = dx / dt;
                        vy = dy / dt;
                        vz = dz / dt;
                        const float pLen = std::hypot(st.prevFwd[0], st.prevFwd[2]);
                        const float cLen = std::hypot(col2[0], col2[2]);
                        if (pLen > 0.1f && cLen > 0.1f)
                        {
                            const float px = st.prevFwd[0] / pLen, pz = st.prevFwd[2] / pLen;
                            const float cx = col2[0] / cLen, cz = col2[2] / cLen;
                            const float crossY = pz * cx - px * cz;
                            const float dotXZ = std::clamp(px * cx + pz * cz, -1.0f, 1.0f);
                            dYawRate = std::atan2(crossY, dotXZ) / dt;
                        }
                    }
                    std::memcpy(st.prevPos, curPos, sizeof(curPos));
                    std::memcpy(st.prevFwd, col2, sizeof(col2));
                }

                // Project world velocity (m/s) into chest local basis (normalized for scale safety)
                const float vLeft = (vx * col0[0] + vy * col0[1] + vz * col0[2]) / l0;
                const float vUp   = (vx * col1[0] + vy * col1[1] + vz * col1[2]) / l1;
                const float vFwd  = (vx * col2[0] + vy * col2[1] + vz * col2[2]) / l2;

                // Sudden braking flare (when sprinting stops, cape momentum billows outward briefly!)
                const float decelFlare = std::clamp((st.prevSpeedFwd - vFwd) * 0.045f, 0.0f, 0.25f);
                st.prevSpeedFwd += (vFwd - st.prevSpeedFwd) * std::min(1.0f, dt * 10.0f);

                // Vex occult aura surge impulse (decays smoothly after summons, Soul Crits, dodges & Roulettes!)
                float surgeBoost = 0.0f;
                if (isVex && g_capeSurgeAmp > 0.002f)
                {
                    surgeBoost = g_capeSurgeAmp;
                    g_capeSurgeAmp *= std::exp(-4.2f * dt);
                    if (g_capeSurgeAmp < 0.002f)
                        g_capeSurgeAmp = 0.0f;
                }

                const float chestFwdLean  = std::max(0.0f, -col2[1] / l2);
                const float chestBackLean = std::max(0.0f,  col2[1] / l2);
                const float horizSpeed = std::hypot(vFwd, vLeft);

                // Advance traveling anime cloth breeze / sprint flutter wave (extra occult ripple on Vex surge!)
                const float waveFreq = 3.2f + std::min(15.0f, horizSpeed * 1.95f) + surgeBoost * 11.0f;
                st.phase += waveFreq * dt;
                if (st.phase > 628.3185f) st.phase -= 628.3185f;
                const float flutterAmp = (isVex ? 0.042f : 0.032f) +
                                         std::min(0.125f, horizSpeed * 0.016f) + surgeBoost * 0.14f;

                const float basePitch = std::clamp(
                    (isVex ? 0.09f : 0.07f) +
                    chestFwdLean * 0.62f +
                    chestBackLean * 0.30f +
                    std::max(0.0f, vFwd) * 0.068f +
                    std::max(0.0f, -vUp) * 0.120f +
                    std::fabs(vLeft) * 0.048f +
                    std::fabs(dYawRate) * 0.052f +
                    decelFlare * 0.85f +
                    surgeBoost * 0.56f,
                    0.05f, 0.90f);
                const float baseRoll = std::clamp(-vLeft * 0.075f + dYawRate * 0.060f, -0.52f, 0.52f);
                const float baseYaw  = std::clamp( vLeft * 0.052f - dYawRate * 0.080f, -0.55f, 0.55f);

                static constexpr float kStiff[3] = {125.0f, 86.0f, 56.0f};
                static constexpr float kDamp[3]  = {15.5f,  11.2f,  7.8f};
                static constexpr float kSegScale[3] = {0.72f, 0.90f, 1.04f};
                for (int k = 0; k < 3; ++k)
                {
                    const float wave = flutterAmp * (0.35f + 0.38f * static_cast<float>(k)) *
                                       std::sin(st.phase - static_cast<float>(k) * 1.25f);
                    const float latWave = (0.015f + std::min(0.055f, horizSpeed * 0.007f) + surgeBoost * 0.05f) *
                                          static_cast<float>(k) * std::cos(st.phase * 0.85f - static_cast<float>(k) * 1.10f);
                    const float tp = std::clamp(basePitch * kSegScale[k] + wave, 0.04f, 0.96f);
                    const float tr = std::clamp(baseRoll * kSegScale[k] + latWave, -0.58f, 0.58f);
                    const float ty = std::clamp(baseYaw * kSegScale[k] - latWave * 0.65f, -0.60f, 0.60f);

                    const float ap = kStiff[k] * (tp - st.pitch[k]) - kDamp[k] * st.pitchVel[k];
                    const float ar = kStiff[k] * (tr - st.roll[k])  - kDamp[k] * st.rollVel[k];
                    const float ay = kStiff[k] * (ty - st.yaw[k])   - kDamp[k] * st.yawVel[k];
                    st.pitchVel[k] = std::clamp(st.pitchVel[k] + ap * dt, -10.0f, 10.0f);
                    st.rollVel[k]  = std::clamp(st.rollVel[k]  + ar * dt, -10.0f, 10.0f);
                    st.yawVel[k]   = std::clamp(st.yawVel[k]   + ay * dt, -10.0f, 10.0f);
                    st.pitch[k] = std::clamp(st.pitch[k] + st.pitchVel[k] * dt, 0.04f, 0.98f);
                    st.roll[k]  = std::clamp(st.roll[k]  + st.rollVel[k]  * dt, -0.62f, 0.62f);
                    st.yaw[k]   = std::clamp(st.yaw[k]   + st.yawVel[k]   * dt, -0.64f, 0.64f);
                }
            }

            // Detect pelvis/belt backward protrusion behind chest (e.g. hit-flinches / crouching)
            float beltProtrude = 0.0f;
            if (ValidRdram(partB17, 0xc0u))
            {
                float posB17[3];
                std::memcpy(posB17, rdram + partB17 + 0x80u + 12u * 4u, sizeof(posB17));
                if (std::isfinite(posB17[0]) && std::isfinite(posB17[1]) && std::isfinite(posB17[2]))
                {
                    const float dx = posB17[0] - curPos[0];
                    const float dy = posB17[1] - curPos[1];
                    const float dz = posB17[2] - curPos[2];
                    const float beltFwd = (dx * col2[0] + dy * col2[1] + dz * col2[2]) / l2;
                    beltProtrude = std::clamp(0.015f - beltFwd, 0.0f, 0.12f);
                }
            }

            float bindB2[3] = {0.0f, 1.36000f, -0.01341f};
            if (ValidRdram(partB2, 0xd0u))
            {
                const float bx = -ReadF32(rdram, partB2 + 0xc0u);
                const float by = -ReadF32(rdram, partB2 + 0xc4u);
                const float bz = -ReadF32(rdram, partB2 + 0xc8u);
                if (std::isfinite(bx) && std::isfinite(by) && std::isfinite(bz) && by > 0.5f && by < 2.5f)
                {
                    bindB2[0] = bx; bindB2[1] = by; bindB2[2] = bz;
                }
            }
            static constexpr float kPivotGodlyHandMan[3][3] = {
                {0.0f, 1.545f, -0.158f}, // P0: b29 collar hinge
                {0.0f, 1.080f, -0.222f}, // P1: b30 mid-cape hinge
                {0.0f, 0.620f, -0.258f}, // P2: b31 lower-cape hinge
            };
            static constexpr float kPivotVex[3][3] = {
                {0.0f, 1.460f, -0.145f}, // P0: b29 upper cloak shoulder hinge
                {0.0f, 1.000f, -0.210f}, // P1: b30 mid cloak crest hinge
                {0.0f, 0.560f, -0.245f}, // P2: b31 lower cloak hem hinge
            };
            const float (*kPivot)[3] = isVex ? kPivotVex : kPivotGodlyHandMan;
            const float extraPitch = beltProtrude * 1.40f;
            const float relPitch[3] = {
                std::clamp(st.pitch[0] + extraPitch, 0.04f, 0.80f),
                std::clamp(st.pitch[1] - st.pitch[0], -0.20f, 0.30f),
                std::clamp(st.pitch[2] - st.pitch[1], -0.24f, 0.32f),
            };
            const float relYaw[3] = {
                st.yaw[0],
                std::clamp(st.yaw[1] - st.yaw[0], -0.35f, 0.35f),
                std::clamp(st.yaw[2] - st.yaw[1], -0.38f, 0.38f),
            };
            const float relRoll[3] = {
                st.roll[0],
                std::clamp(st.roll[1] - st.roll[0], -0.35f, 0.35f),
                std::clamp(st.roll[2] - st.roll[1], -0.38f, 0.38f),
            };

            float mParent[16];
            std::memcpy(mParent, mB2, sizeof(mParent));
            float prevPivot[3] = {bindB2[0], bindB2[1], bindB2[2]};
            for (int k = 0; k < 3; ++k)
            {
                float bindCape[3] = {0.0f, 1.65001f, -0.02341f};
                if (ValidRdram(partCape[k], 0xd0u))
                {
                    const float cx = -ReadF32(rdram, partCape[k] + 0xc0u);
                    const float cy = -ReadF32(rdram, partCape[k] + 0xc4u);
                    const float cz = -ReadF32(rdram, partCape[k] + 0xc8u);
                    if (std::isfinite(cx) && std::isfinite(cy) && std::isfinite(cz) && cy > 0.5f && cy < 2.5f)
                    {
                        bindCape[0] = cx; bindCape[1] = cy; bindCape[2] = cz;
                    }
                }
                float tStep[16], rLink[16], mLink[16], tToBind[16], mWorld[16], tmp[16];
                MatTransColMajor(kPivot[k][0] - prevPivot[0],
                                 kPivot[k][1] - prevPivot[1],
                                 kPivot[k][2] - prevPivot[2], tStep);
                MatEulerXYZColMajor(+relPitch[k], relYaw[k], relRoll[k], rLink);
                MatMulColMajor(mParent, tStep, tmp);
                MatMulColMajor(tmp, rLink, mLink);

                MatTransColMajor(bindCape[0] - kPivot[k][0],
                                 bindCape[1] - kPivot[k][1],
                                 bindCape[2] - kPivot[k][2], tToBind);
                MatMulColMajor(mLink, tToBind, mWorld);
                std::memcpy(rdram + partCape[k] + 0x80u, mWorld, sizeof(mWorld));

                std::memcpy(mParent, mLink, sizeof(mParent));
                prevPivot[0] = kPivot[k][0];
                prevPivot[1] = kPivot[k][1];
                prevPivot[2] = kPivot[k][2];
            }

            if (g_capeLogCount < 4u)
            {
                ++g_capeLogCount;
                std::fprintf(stderr,
                             "[char-mod] %s-cape LIVE (pre-Trans): obj=0x%08x bindB2=(%.3f,%.3f,%.3f) "
                             "pitch=(%.2f,%.2f,%.2f) yaw=%.2f roll=%.2f\n",
                             isVex ? "vex" : "godly_hand_man",
                             objAddr, bindB2[0], bindB2[1], bindB2[2],
                             st.pitch[0], st.pitch[1], st.pitch[2], st.yaw[0], st.roll[0]);
                std::fflush(stderr);
            }
        }

        // Updates Vex's v2 Articulated Fist Curl (b26 R / b27 L) and Mid-Combo 3D Transforming Demon Arm (b28)!
        // Runs directly inside HookModelTrans right before cModel_Trans uploads bone matrices to VU1:
        //   - Curls b26/b27 into SOLID TIGHT CLENCHED FISTS (+-118 deg + palm tuck) whenever punching/attacking,
        //     and smoothly opens into menacing occult claws when idle, running, summoning, or taunting!
        //   - Keeps b28 (3D Demon Arm) collapsed to scale=0.0001 normally, then explosively morphs it onto
        //     whichever striking arm Vex hits with (Right b08 OR RotY(pi)-aligned Left b14) during Crits,
        //     Fire Launchers & Combo Finishers, and immediately transforms back to Vex's human arm!
        void UpdateVexHandsAndDemonArm(uint8_t *rdram, uint32_t objAddr)
        {
            if (!ValidRdram(objAddr, 0x300u))
                return;
            if (ReadU8(rdram, objAddr + 0x2b4u) < 32u)
                return;
            const uint32_t partsArr = ReadU32(rdram, objAddr + 0x278u);
            if (!ValidRdram(partsArr, 32u * 4u))
                return;

            const uint32_t partB2  = ReadU32(rdram, partsArr + 2u * 4u);
            const uint32_t partB8  = ReadU32(rdram, partsArr + 8u * 4u);
            const uint32_t partB9  = ReadU32(rdram, partsArr + 9u * 4u);
            const uint32_t partB10 = ReadU32(rdram, partsArr + 10u * 4u);
            const uint32_t partB14 = ReadU32(rdram, partsArr + 14u * 4u);
            const uint32_t partB15 = ReadU32(rdram, partsArr + 15u * 4u);
            const uint32_t partB16 = ReadU32(rdram, partsArr + 16u * 4u);
            const uint32_t partB26 = ReadU32(rdram, partsArr + 26u * 4u);
            const uint32_t partB27 = ReadU32(rdram, partsArr + 27u * 4u);
            const uint32_t partB28 = ReadU32(rdram, partsArr + 28u * 4u);
            if (!ValidRdram(partB2, 0xd0u) || !ValidRdram(partB8, 0xd0u) ||
                !ValidRdram(partB10, 0xd0u) || !ValidRdram(partB14, 0xd0u) ||
                !ValidRdram(partB16, 0xd0u) || !ValidRdram(partB26, 0xd0u) ||
                !ValidRdram(partB27, 0xd0u) || !ValidRdram(partB28, 0xd0u))
                return;

            auto readBind = [&](uint32_t part, float fbX, float fbY, float fbZ, float out[3]) {
                // CRITICAL: pl00.dat bones b26/b27/b28 can have invBindPos == (0,0,0) in cParts+0xc0!
                // We MUST accept (0,0,0) verbatim (NOT reject by<=0.1f!), because cModel_Trans adds
                // exact part+0xc0u when skinning — rejecting 0 shifts vertices by +bindPos!
                const float bx = -ReadF32(rdram, part + 0xc0u);
                const float by = -ReadF32(rdram, part + 0xc4u);
                const float bz = -ReadF32(rdram, part + 0xc8u);
                if (std::isfinite(bx) && std::isfinite(by) && std::isfinite(bz) &&
                    std::fabs(bx) < 10.0f && std::fabs(by) < 10.0f && std::fabs(bz) < 10.0f)
                {
                    out[0] = bx; out[1] = by; out[2] = bz;
                }
                else
                {
                    out[0] = fbX; out[1] = fbY; out[2] = fbZ;
                }
            };

            const uint32_t playerPtr = ReadU32(rdram, kAddrPlayerPtr);
            const bool isPlayer = (objAddr == playerPtr);
            const int64_t nowMs = NowMonoMs();
            const int64_t nowNs = std::chrono::duration_cast<std::chrono::nanoseconds>(
                                      std::chrono::steady_clock::now().time_since_epoch())
                                      .count();
            const uint8_t frameDiv = ReadU8(rdram, 0x00747a09u);
            const float dt = (frameDiv == 1u) ? (1.0f / 60.0f) : (1.0f / 30.0f);

            // 1. Compute target Fist Curl (0.0 = open occult hand, 1.0 = tight clenched boxing fist!)
            float tgtR = 0.0f, tgtL = 0.0f;
            if (isPlayer)
            {
                const uint8_t st2f4 = ReadU8(rdram, objAddr + 0x2f4u);
                const uint8_t st2f5 = ReadU8(rdram, objAddr + 0x2f5u);
                const bool openOverride = (nowMs < g_vexOpenPalmUntilMs);
                const bool punchWindow = (nowMs < g_vexFistPunchUntilMs);
                // Close both hands into solid clenched fists during punches, combos, dash attacks,
                // stomps, pummels (st2f5==0x38), and active st2f4==1 melee states (unless open-palm chant/taunt/spank)!
                const bool inMeleeAttack = punchWindow ||
                                           (st2f4 == 1u) ||
                                           (st2f4 == 0u && (st2f5 == 0x04u || st2f5 == 0x05u ||
                                                            st2f5 == 0x0cu || st2f5 == 0x11u ||
                                                            st2f5 == 0x38u));
                if (inMeleeAttack && !openOverride)
                {
                    tgtR = 1.0f;
                    tgtL = 1.0f;
                }
            }
            if (isPlayer && ((nowNs - g_vexLastHandsStepNs) >= 8000000LL || g_vexLastHandsStepNs == 0))
            {
                g_vexLastHandsStepNs = nowNs;
                const float rateR = (tgtR > g_vexCurlR) ? 24.0f : 11.0f;
                const float rateL = (tgtL > g_vexCurlL) ? 24.0f : 11.0f;
                g_vexCurlR += (tgtR - g_vexCurlR) * std::min(1.0f, dt * rateR);
                g_vexCurlL += (tgtL - g_vexCurlL) * std::min(1.0f, dt * rateL);
            }
            const float curlR = isPlayer ? std::clamp(g_vexCurlR, 0.0f, 1.0f) : 0.0f;
            const float curlL = isPlayer ? std::clamp(g_vexCurlL, 0.0f, 1.0f) : 0.0f;

            // Helper: attach finger bone (b26 or b27) cleanly onto its hand bone (b10 or b16) with knuckle curl!
            auto applyFistCurl = [&](uint32_t partHand, uint32_t partFing,
                                     const float fbHand[3], const float pivotK[3],
                                     float signX, float curl) {
                float mHand[16];
                std::memcpy(mHand, rdram + partHand + 0x80u, sizeof(mHand));
                for (float v : mHand)
                    if (!std::isfinite(v))
                        return;
                float bindH[3], bindF[3];
                readBind(partHand, fbHand[0], fbHand[1], fbHand[2], bindH);
                readBind(partFing, pivotK[0], pivotK[1], pivotK[2], bindF);

                // Local transform at knuckle pivot K:
                //   Right (signX=-1): Rz(+2.06 * curl) curls -X fingers downward (-Y) flush into palm!
                //   Left  (signX=+1): Rz(-2.06 * curl) curls +X fingers downward (-Y) flush into palm!
                const float angZ = (-signX) * 2.06f * curl;
                const float tuckX = (-signX) * 0.012f * curl;
                const float tuckY = 0.010f * curl;
                const float scaleX = 1.0f - 0.14f * curl;

                float tToPivot[16], tTuck[16], rCurl[16], tToBind[16], tmp1[16], tmp2[16], mWorld[16];
                MatTransColMajor(pivotK[0] - bindH[0], pivotK[1] - bindH[1], pivotK[2] - bindH[2], tToPivot);
                MatTransColMajor(tuckX, tuckY, 0.0f, tTuck);
                MatEulerXYZColMajor(0.0f, 0.0f, angZ, rCurl);
                // Apply compact finger length scale along local X before rotating into palm
                rCurl[0] *= scaleX; rCurl[1] *= scaleX; rCurl[2] *= scaleX;

                MatMulColMajor(mHand, tToPivot, tmp1);
                MatMulColMajor(tmp1, tTuck, tmp2);
                MatMulColMajor(tmp2, rCurl, tmp1);
                MatTransColMajor(bindF[0] - pivotK[0], bindF[1] - pivotK[1], bindF[2] - pivotK[2], tToBind);
                MatMulColMajor(tmp1, tToBind, mWorld);
                std::memcpy(rdram + partFing + 0x80u, mWorld, sizeof(mWorld));
            };

            static constexpr float kFbHandR[3] = {-0.70101f, 1.50784f, -0.03441f};
            static constexpr float kFbHandL[3] = {+0.70101f, 1.50783f, -0.03441f};
            static constexpr float kPivotKnR[3] = {-0.778f, 1.498f, -0.020f};
            static constexpr float kPivotKnL[3] = {+0.778f, 1.498f, -0.020f};
            applyFistCurl(partB10, partB26, kFbHandR, kPivotKnR, -1.0f, curlR);
            applyFistCurl(partB16, partB27, kFbHandL, kPivotKnL, +1.0f, curlL);

            // 2. Mid-Combo 3D Transforming Demon Arm (b28):
            //    Pop-in (0..65ms: 0 -> 1.24x) -> hold menacing (1.18x) -> snappy transform-back (last 130ms: 1.18x -> 0)!
            float demonScale = 0.0f;
            if (isPlayer && g_demonArmDurMs > 0 && nowMs >= g_demonArmStartMs)
            {
                const int64_t elapsed = nowMs - g_demonArmStartMs;
                if (elapsed < g_demonArmDurMs)
                {
                    const float e = static_cast<float>(elapsed);
                    const float dur = static_cast<float>(g_demonArmDurMs);
                    if (e < 65.0f)
                    {
                        const float u = e / 65.0f;
                        const float s = u * u * (3.0f - 2.0f * u);
                        demonScale = 1.25f * s;
                    }
                    else if (e < dur - 130.0f)
                    {
                        const float pulse = std::sin(e * 0.035f) * 0.03f;
                        demonScale = 1.18f + pulse;
                    }
                    else
                    {
                        const float u = std::clamp((dur - e) / 130.0f, 0.0f, 1.0f);
                        const float s = u * u * (3.0f - 2.0f * u);
                        demonScale = 1.18f * s;
                    }
                }
                else
                {
                    g_demonArmDurMs = 0;
                }
            }

            float bindB28[3];
            readBind(partB28, -0.43601f, 1.50784f, -0.03441f, bindB28);

            if (demonScale <= 0.005f)
            {
                // Completely hidden inside chest at scale=0.0001!
                float mHide[16];
                std::memset(mHide, 0, sizeof(mHide));
                mHide[0] = 0.0001f;
                mHide[5] = 0.0001f;
                mHide[10] = 0.0001f;
                mHide[15] = 1.0f;
                mHide[12] = ReadF32(rdram, partB2 + 0x80u + 12u * 4u);
                mHide[13] = ReadF32(rdram, partB2 + 0x80u + 13u * 4u);
                mHide[14] = ReadF32(rdram, partB2 + 0x80u + 14u * 4u);
                std::memcpy(rdram + partB28 + 0x80u, mHide, sizeof(mHide));
                return;
            }

            static constexpr float kElbowR[3] = {-0.43601f, 1.50784f, -0.03441f};
            static constexpr float kElbowL[3] = {+0.43601f, 1.50783f, -0.03441f};
            const bool isLeft = (g_demonArmSide != 0);
            const uint32_t parentForearm = isLeft ? partB14 : partB8;
            float mForearm[16];
            std::memcpy(mForearm, rdram + parentForearm + 0x80u, sizeof(mForearm));
            for (float v : mForearm)
                if (!std::isfinite(v))
                    return;

            float bindParent[3];
            if (isLeft)
                readBind(partB14, kElbowL[0], kElbowL[1], kElbowL[2], bindParent);
            else
                readBind(partB8, kElbowR[0], kElbowR[1], kElbowR[2], bindParent);

            const float *elbowAnchor = isLeft ? kElbowL : kElbowR;
            float tAnchor[16], mScaleRot[16], tToBind[16], tmp[16], mWorld[16];
            MatTransColMajor(elbowAnchor[0] - bindParent[0],
                             elbowAnchor[1] - bindParent[1],
                             elbowAnchor[2] - bindParent[2], tAnchor);
            std::memset(mScaleRot, 0, sizeof(mScaleRot));
            if (isLeft)
            {
                // RotY(pi) * UniformScale(demonScale) -> det = +demonScale^3 (ZERO inside-out winding!)
                // Maps Right-Arm bind vector (-dx, dy, dz) -> Left-Arm (+dx, dy, -dz), keeping +Y up & claws hooked down!
                mScaleRot[0]  = -demonScale;
                mScaleRot[5]  = +demonScale;
                mScaleRot[10] = -demonScale;
                mScaleRot[15] = 1.0f;
            }
            else
            {
                mScaleRot[0]  = demonScale;
                mScaleRot[5]  = demonScale;
                mScaleRot[10] = demonScale;
                mScaleRot[15] = 1.0f;
            }

            MatMulColMajor(mForearm, tAnchor, tmp);
            MatMulColMajor(tmp, mScaleRot, mWorld);
            // Notice: Demon Arm mesh vertices are in Right-Arm bind pose anchored at kElbowR!
            MatTransColMajor(bindB28[0] - kElbowR[0],
                             bindB28[1] - kElbowR[1],
                             bindB28[2] - kElbowR[2], tToBind);
            MatMulColMajor(mWorld, tToBind, tmp);
            std::memcpy(rdram + partB28 + 0x80u, tmp, sizeof(tmp));

            // While Demon Arm is strongly transformed (>0.45), tuck the normal human hand cleanly inside
            // the monstrous Demon Gauntlet so human fingers never poke through the obsidian claws!
            if (demonScale > 0.45f)
            {
                const float tuckAlpha = std::clamp((demonScale - 0.45f) / 0.70f, 0.0f, 1.0f);
                const float humanShrink = 1.0f - 0.46f * tuckAlpha;
                auto shrinkBone = [&](uint32_t part) {
                    if (!ValidRdram(part, 0xc0u)) return;
                    float m[16];
                    std::memcpy(m, rdram + part + 0x80u, sizeof(m));
                    for (int c = 0; c < 3; ++c)
                        for (int r = 0; r < 3; ++r)
                            m[c * 4 + r] *= humanShrink;
                    std::memcpy(rdram + part + 0x80u, m, sizeof(m));
                };
                if (isLeft)
                {
                    shrinkBone(partB15);
                    shrinkBone(partB16);
                    shrinkBone(partB27);
                }
                else
                {
                    shrinkBone(partB9);
                    shrinkBone(partB10);
                    shrinkBone(partB26);
                }
            }
        }

        // ==================================================================
        // CJ (Carl Johnson, GTA San Andreas — CharacterModel::Count = 11)
        //   - 6-Bone Dynamic 3D Weapon Attachment (b26..b31 on Right Hand b10)
        //   - Authentic GTA SA Run-to-Stop Skid Slide + Real Vertical Jump/Air/Fall/Land
        //   - Full 7-Weapon Arsenal (Fists, Bat, Deagle, Shotgun, SMG, AK-47, RPG)
        //   - Live HUD State & Quick Save/Load Persistence ("CJSA" @ 0x01ffaf80)
        // ==================================================================
        static constexpr int kCjWeaponCount = 7;
        static constexpr int kCjClipSizes[kCjWeaponCount] = {0, 0, 7, 8, 50, 30, 1};
        static constexpr int kCjReserveAmmo[kCjWeaponCount] = {-1, -1, 9999, 9999, 9999, 9999, 9999};

        struct CjRuntimeState
        {
            std::atomic<int> weaponId{0};
            std::atomic<bool> fireHeld{false};
            std::atomic<bool> pendingFireTap{false};
            std::atomic<int64_t> pendingJumpMs{0};
            std::atomic<bool> pendingReload{false};
            std::atomic<bool> aimActive{false};
            std::atomic<bool> pendingCycleTarget{false};
            std::atomic<int> hudState[9]{};
            std::atomic<int> aimState[5]{};

            int clipAmmo[kCjWeaponCount] = {0, 0, 7, 8, 50, 30, 1};
            int64_t reloadingUntilMs = 0;
            int64_t nextFireAllowedMs = 0;
            int64_t lastFireMs = 0;
            int fistComboStep = 0;
            int batComboStep = 0;
            float recoilAmount = 0.0f;
            int64_t lastStepMs = 0;

            // GTA SA Gun Aiming & Target Lock-On
            uint32_t lockedTargetEm = 0u;
            bool hasLockedTarget = false;
            float lockedAimYaw = 0.0f;
            float lockedAimPitch = 0.0f;
            uint16_t curAimMotSlot = 0u;
            int64_t lastAimLogMs = 0;

            // Locomotion & Run-to-Stop Skid Slide
            bool prevPosValid = false;
            float prevPlX = 0.0f, prevPlY = 0.0f, prevPlZ = 0.0f;
            float runDirX = 0.0f, runDirZ = 1.0f;
            float lastRunSpeed = 0.0f;
            int64_t highSpeedAccumMs = 0;
            bool slideActive = false;
            float slideVelX = 0.0f, slideVelZ = 0.0f;
            int64_t slideStartMs = 0;
            int64_t slideUntilMs = 0;
            int64_t lastMoveLogMs = 0;

            // Real Vertical Jump, Air Arc, Fall & Land
            int jumpState = 0; // 0=grounded, 1=launch, 2=glide, 3=fall, 4=land
            float groundY = 0.0f;
            float airOffsetY = 0.0f;
            float velY = 0.0f;
            int64_t jumpStartMs = 0;
            int64_t landUntilMs = 0;
            int64_t lastGroundedMs = 0;

            // GTA SA Building / Ledge Climbing (0=none, 1=pull, 2=stand, 3=finish, 4=on_ledge)
            int climbState = 0;
            int64_t climbStartMs = 0;
            float climbStartX = 0.0f, climbStartY = 0.0f, climbStartZ = 0.0f;
            float climbDirX = 0.0f, climbDirZ = 1.0f;
            float ledgeTargetX = 0.0f, ledgeTargetZ = 0.0f;
            float ledgeHeight = 0.0f;
            int wallBlockFrames = 0;

            // GTA SA Atmosphere (Wanted Stars, Cash, Banners) & Quick Load
            int wantedStars = 0;
            int64_t lastCrimeMs = 0;
            int bonusCash = 350; // Classic CJ starting pocket cash ($350)!
            int cachedGold = 0;
            int bannerId = 0;
            int64_t bannerUntilMs = 0;
            bool needRestoreAfterLoad = false;
            uint32_t diagLogCount = 0;
        };
        CjRuntimeState g_cj{};

        inline void SetCjBanner(int id, int64_t durationMs)
        {
            g_cj.bannerId = id;
            g_cj.bannerUntilMs = NowMonoMs() + durationMs;
        }

        void UpdateCjHudAtomics()
        {
            const int64_t now = NowMonoMs();
            const int w = std::clamp(g_cj.weaponId.load(std::memory_order_relaxed), 0, kCjWeaponCount - 1);
            int curBanner = g_cj.bannerId;
            if (g_cj.reloadingUntilMs > now)
                curBanner = 3; // RELOADING...
            else if (curBanner != 0 && now >= g_cj.bannerUntilMs)
                curBanner = 0;

            g_cj.hudState[0].store(w, std::memory_order_relaxed);
            g_cj.hudState[1].store(g_cj.clipAmmo[w], std::memory_order_relaxed);
            g_cj.hudState[2].store(kCjClipSizes[w], std::memory_order_relaxed);
            g_cj.hudState[3].store(kCjReserveAmmo[w], std::memory_order_relaxed);
            g_cj.hudState[4].store(g_cj.jumpState, std::memory_order_relaxed);
            g_cj.hudState[5].store(g_cj.slideActive ? 1 : 0, std::memory_order_relaxed);
            g_cj.hudState[6].store(std::clamp(g_cj.wantedStars, 0, 6), std::memory_order_relaxed);
            g_cj.hudState[7].store(std::max(0, g_cj.cachedGold + g_cj.bonusCash), std::memory_order_relaxed);
            g_cj.hudState[8].store(curBanner, std::memory_order_release);
        }

        void SyncCjStateToRdram(uint8_t *rdram)
        {
            if (!rdram || !ValidRdram(kCjSaveRdramAddr, 0x40u))
                return;
            WriteU32(rdram, kCjSaveRdramAddr + 0x00u, kCjSaveMagic);
            WriteU32(rdram, kCjSaveRdramAddr + 0x04u,
                     static_cast<uint32_t>(std::clamp(g_cj.weaponId.load(std::memory_order_relaxed), 0, kCjWeaponCount - 1)));
            WriteU32(rdram, kCjSaveRdramAddr + 0x08u, static_cast<uint32_t>(std::clamp(g_cj.wantedStars, 0, 6)));
            WriteU32(rdram, kCjSaveRdramAddr + 0x0cu, static_cast<uint32_t>(std::max(0, g_cj.bonusCash)));
            for (int i = 0; i < kCjWeaponCount; ++i)
                WriteU32(rdram, kCjSaveRdramAddr + 0x10u + static_cast<uint32_t>(i) * 4u,
                         static_cast<uint32_t>(std::clamp(g_cj.clipAmmo[i], 0, kCjClipSizes[i])));
        }

        void RestoreCjStateFromRdram(uint8_t *rdram)
        {
            g_cj.needRestoreAfterLoad = false;
            if (!rdram || !ValidRdram(kCjSaveRdramAddr, 0x40u))
                return;
            if (ReadU32(rdram, kCjSaveRdramAddr + 0x00u) != kCjSaveMagic)
                return;
            const int savedW = std::clamp<int>(static_cast<int>(ReadU32(rdram, kCjSaveRdramAddr + 0x04u)), 0, kCjWeaponCount - 1);
            g_cj.weaponId.store(savedW, std::memory_order_release);
            g_cj.wantedStars = std::clamp<int>(static_cast<int>(ReadU32(rdram, kCjSaveRdramAddr + 0x08u)), 0, 6);
            g_cj.bonusCash = std::clamp<int>(static_cast<int>(ReadU32(rdram, kCjSaveRdramAddr + 0x0cu)), 0, 9999999);
            for (int i = 0; i < kCjWeaponCount; ++i)
            {
                const int c = static_cast<int>(ReadU32(rdram, kCjSaveRdramAddr + 0x10u + static_cast<uint32_t>(i) * 4u));
                g_cj.clipAmmo[i] = std::clamp(c, 0, kCjClipSizes[i]);
            }
            UpdateCjHudAtomics();
            std::fprintf(stderr, "[char-mod] cj-save RESTORED: weapon=%d stars=%d bonusCash=%d\n",
                         savedW, g_cj.wantedStars, g_cj.bonusCash);
            std::fflush(stderr);
        }

        void ResetCjTransientState()
        {
            g_cj.prevPosValid = false;
            g_cj.highSpeedAccumMs = 0;
            g_cj.lastRunSpeed = 0.0f;
            g_cj.slideActive = false;
            g_cj.slideVelX = 0.0f;
            g_cj.slideVelZ = 0.0f;
            g_cj.slideUntilMs = 0;
            g_cj.jumpState = 0;
            g_cj.airOffsetY = 0.0f;
            g_cj.velY = 0.0f;
            g_cj.landUntilMs = 0;
            g_cj.climbState = 0;
            g_cj.wallBlockFrames = 0;
            g_cj.lockedTargetEm = 0u;
            g_cj.hasLockedTarget = false;
            g_cj.curAimMotSlot = 0u;
            g_cj.aimActive.store(false, std::memory_order_relaxed);
            g_cj.pendingCycleTarget.store(false, std::memory_order_relaxed);
            for (int i = 0; i < 5; ++i)
                g_cj.aimState[i].store(0, std::memory_order_relaxed);
            g_cj.recoilAmount = 0.0f;
            g_cj.reloadingUntilMs = 0;
            g_cj.pendingFireTap.store(false, std::memory_order_relaxed);
            g_cj.pendingJumpMs.store(0, std::memory_order_relaxed);
            g_cj.pendingReload.store(false, std::memory_order_relaxed);
            UpdateCjHudAtomics();
        }

        // Updates CJ's 6 toggleable GTA SA 3D Weapon Bones (b26=Bat, b27=Deagle, b28=Shotgun,
        // b29=SMG, b30=AK-47, b31=RPG) right before cModel_Trans uploads bone matrices to VU1:
        //   - Collapses all non-equipped weapon bones (or all 6 when unarmed/cutscene) to scale=0.0001 inside b2!
        //   - Snaps the active weapon bone cleanly onto Right Hand (b10) with local -Z / +X-pitch recoil kickback!
        void UpdateCjWeaponBones(uint8_t *rdram, uint32_t objAddr)
        {
            if (!ValidRdram(objAddr, 0x300u))
                return;
            if (ReadU8(rdram, objAddr + 0x2b4u) < 32u)
                return;
            const uint32_t partsArr = ReadU32(rdram, objAddr + 0x278u);
            if (!ValidRdram(partsArr, 32u * 4u))
                return;

            const uint32_t partB2  = ReadU32(rdram, partsArr + 2u * 4u);
            const uint32_t partB10 = ReadU32(rdram, partsArr + 10u * 4u);
            if (!ValidRdram(partB2, 0xd0u) || !ValidRdram(partB10, 0xd0u))
                return;

            const uint32_t playerPtr = ReadU32(rdram, kAddrPlayerPtr);
            const bool isPlayer = (objAddr == playerPtr);
            const bool inCutscene = (ReadU32(rdram, 0x00747a84u) & 0x20000000u) != 0u;
            const int activeWep = (isPlayer && !inCutscene)
                                      ? std::clamp(g_cj.weaponId.load(std::memory_order_relaxed), 0, kCjWeaponCount - 1)
                                      : 0;
            const int activeBone = (activeWep >= 1 && activeWep <= 6) ? (25 + activeWep) : -1;

            float mHide[16];
            std::memset(mHide, 0, sizeof(mHide));
            mHide[0] = 0.0001f;
            mHide[5] = 0.0001f;
            mHide[10] = 0.0001f;
            mHide[15] = 1.0f;
            mHide[12] = ReadF32(rdram, partB2 + 0x80u + 12u * 4u);
            mHide[13] = ReadF32(rdram, partB2 + 0x80u + 13u * 4u);
            mHide[14] = ReadF32(rdram, partB2 + 0x80u + 14u * 4u);

            float mHand[16];
            std::memcpy(mHand, rdram + partB10 + 0x80u, sizeof(mHand));
            bool handValid = true;
            for (float v : mHand)
                if (!std::isfinite(v))
                    handValid = false;

            auto readBind = [&](uint32_t part, float fbX, float fbY, float fbZ, float out[3]) {
                const float bx = -ReadF32(rdram, part + 0xc0u);
                const float by = -ReadF32(rdram, part + 0xc4u);
                const float bz = -ReadF32(rdram, part + 0xc8u);
                if (std::isfinite(bx) && std::isfinite(by) && std::isfinite(bz) &&
                    std::fabs(bx) < 10.0f && std::fabs(by) < 10.0f && std::fabs(bz) < 10.0f)
                {
                    out[0] = bx; out[1] = by; out[2] = bz;
                }
                else
                {
                    out[0] = fbX; out[1] = fbY; out[2] = fbZ;
                }
            };

            static constexpr float kHandBindFb[3] = {-0.70101f, 1.50784f, -0.03441f};
            static constexpr float kGripAnchor[3] = {-0.75500f, 1.49500f, -0.02500f};
            float bindH[3];
            readBind(partB10, kHandBindFb[0], kHandBindFb[1], kHandBindFb[2], bindH);

            // Compute exact world position of CJ's right hand grip: P_hand = mHand * (kGripAnchor - bindH)
            const float relH[3] = {
                kGripAnchor[0] - bindH[0],
                kGripAnchor[1] - bindH[1],
                kGripAnchor[2] - bindH[2],
            };
            const float handWorldX = mHand[0] * relH[0] + mHand[4] * relH[1] + mHand[8] * relH[2] + mHand[12];
            const float handWorldY = mHand[1] * relH[0] + mHand[5] * relH[1] + mHand[9] * relH[2] + mHand[13];
            const float handWorldZ = mHand[2] * relH[0] + mHand[6] * relH[1] + mHand[10] * relH[2] + mHand[14];
            const float plYaw = ReadF32(rdram, objAddr + 0x104u);
            const int64_t nowMs = NowMonoMs();
            const bool isAiming = g_cj.aimActive.load(std::memory_order_relaxed) && (activeWep >= 2);
            const bool aimingOrFiring = (isAiming ||
                                         g_cj.fireHeld.load(std::memory_order_relaxed) ||
                                         (nowMs - g_cj.lastFireMs) < 950);

            for (int b = 26; b <= 31; ++b)
            {
                const uint32_t partW = ReadU32(rdram, partsArr + static_cast<uint32_t>(b) * 4u);
                if (!ValidRdram(partW, 0xd0u))
                    continue;
                if (b != activeBone || !handValid)
                {
                    std::memcpy(rdram + partW + 0x80u, mHide, sizeof(mHide));
                    continue;
                }

                float bindW[3];
                readBind(partW, kGripAnchor[0], kGripAnchor[1], kGripAnchor[2], bindW);

                float tToBind[16], tmp1[16], tmp2[16], mWorld[16];
                MatTransColMajor(bindW[0] - kGripAnchor[0],
                                 bindW[1] - kGripAnchor[1],
                                 bindW[2] - kGripAnchor[2], tToBind);

                if (activeWep == 1)
                {
                    // Baseball Bat (b26): locked to Right Hand palm (b10), rotated -90° around Y so
                    // the bat shaft (+Z in cj_scr.bin) extends straight out along CJ's hand/swing arc (-X)!
                    float tAnchor[16], rBat[16];
                    MatTransColMajor(relH[0], relH[1], relH[2], tAnchor);
                    MatEulerXYZColMajor(0.0f, -1.5707963f, 0.0f, rBat);
                    MatMulColMajor(mHand, tAnchor, tmp1);
                    MatMulColMajor(tmp1, rBat, tmp2);
                    MatMulColMajor(tmp2, tToBind, mWorld);
                }
                else
                {
                    // All 5 Firearms (b27=Deagle, b28=Shotgun, b29=SMG, b30=AK-47, b31=RPG):
                    // Anchored to CJ's exact Right Hand world position (zero floating!) and aligned
                    // cleanly to CJ's forward aim yaw (plYaw) so barrel (+Z) ALWAYS points straight
                    // forward and sights (+Y) ALWAYS point straight up (zero vertical/sideways gun!).
                    const float rec = std::clamp(g_cj.recoilAmount, 0.0f, 1.0f);
                    const float kickZ = -0.075f * rec;
                    // Level forward aim while shooting/aiming; relaxed slight downward carry when idle!
                    const float aimYawWep = (isAiming && g_cj.hasLockedTarget) ? g_cj.lockedAimYaw : plYaw;
                    const float carryPitch = (isAiming && g_cj.hasLockedTarget)
                                                 ? -g_cj.lockedAimPitch
                                                 : (aimingOrFiring ? 0.0f : (activeWep == 6 ? 0.05f : 0.24f));
                    const float pitchTotal = carryPitch - 0.22f * rec;

                    float tHandWorld[16], rYaw[16], tKick[16], rPitch[16];
                    MatTransColMajor(handWorldX, handWorldY, handWorldZ, tHandWorld);
                    MatEulerXYZColMajor(0.0f, aimYawWep, 0.0f, rYaw);
                    MatTransColMajor(0.0f, 0.0f, kickZ, tKick);
                    MatEulerXYZColMajor(pitchTotal, 0.0f, 0.0f, rPitch);

                    MatMulColMajor(tHandWorld, rYaw, tmp1);
                    MatMulColMajor(tmp1, tKick, tmp2);
                    MatMulColMajor(tmp2, rPitch, tmp1);
                    MatMulColMajor(tmp1, tToBind, mWorld);
                }
                std::memcpy(rdram + partW + 0x80u, mWorld, sizeof(mWorld));
            }
        }

        void RegisterSwappedActor(uint32_t objAddr, uint32_t datPtr, uint32_t origMdPtr, uint32_t origTm3Ptr,
                                  uint16_t objId, int appliedModel, bool isGameplayPlayer, bool isCutsceneEl)
        {
            for (int i = 0; i < g_swappedActorCount; ++i)
            {
                if (g_swappedActors[i].objAddr == objAddr)
                {
                    g_swappedActors[i].datPtr = datPtr;
                    if (origMdPtr != 0u) g_swappedActors[i].origMdPtr = origMdPtr;
                    if (origTm3Ptr != 0u) g_swappedActors[i].origTm3Ptr = origTm3Ptr;
                    g_swappedActors[i].objId = objId;
                    g_swappedActors[i].appliedModel = appliedModel;
                    g_swappedActors[i].isGameplayPlayer = isGameplayPlayer;
                    g_swappedActors[i].isCutsceneEl = isCutsceneEl;
                    return;
                }
            }
            if (g_swappedActorCount >= kMaxSwappedActors)
            {
                // Evict oldest non-gameplay cutscene actor
                int evict = 0;
                for (int i = 0; i < g_swappedActorCount; ++i)
                {
                    if (!g_swappedActors[i].isGameplayPlayer)
                    {
                        evict = i;
                        break;
                    }
                }
                for (int i = evict; i + 1 < g_swappedActorCount; ++i)
                    g_swappedActors[i] = g_swappedActors[i + 1];
                --g_swappedActorCount;
            }
            g_swappedActors[g_swappedActorCount++] = {
                objAddr, datPtr, origMdPtr, origTm3Ptr, objId, appliedModel, isGameplayPlayer, isCutsceneEl};
        }

        SwappedActor *FindSwappedActor(uint32_t objAddr)
        {
            for (int i = 0; i < g_swappedActorCount; ++i)
            {
                if (g_swappedActors[i].objAddr == objAddr)
                    return &g_swappedActors[i];
            }
            return nullptr;
        }

        void UnregisterSwappedActor(uint32_t objAddr)
        {
            for (int i = 0; i < g_swappedActorCount; ++i)
            {
                if (g_swappedActors[i].objAddr == objAddr)
                {
                    for (int j = i; j + 1 < g_swappedActorCount; ++j)
                        g_swappedActors[j] = g_swappedActors[j + 1];
                    --g_swappedActorCount;
                    break;
                }
            }
            g_capeStates.erase(objAddr);
        }

        void PurgeCutsceneActors()
        {
            int dst = 0;
            for (int i = 0; i < g_swappedActorCount; ++i)
            {
                if (g_swappedActors[i].isGameplayPlayer)
                {
                    g_swappedActors[dst++] = g_swappedActors[i];
                }
                else
                {
                    g_capeStates.erase(g_swappedActors[i].objAddr);
                }
            }
            g_swappedActorCount = dst;
        }

        bool HasSwappedCutsceneActor()
        {
            for (int i = 0; i < g_swappedActorCount; ++i)
            {
                if (!g_swappedActors[i].isGameplayPlayer && g_swappedActors[i].appliedModel > 0)
                    return true;
            }
            return false;
        }

        // Cutscene actors (elXX & event-pl) bake world-space stage coordinates (X, Y, Z) directly into
        // bone 0 of their cutscene mtb3; scaling m_scale above 1.0f shifts them meters off-mark (half
        // offscreen) and floats them above the floor! Keep cutscene actors at 1.00f while giving gameplay
        // players their authentic towering Capcom scale (1.20x Demons, 1.05x Azel, 1.00x Citizen/Stickman).
        void EnforceActorScale(uint8_t *rdram, uint32_t objAddr, int modelId, bool isCutsceneActor)
        {
            if (!ValidRdram(objAddr, 0x120u))
                return;
            const float s = isCutsceneActor
                                ? 1.00f
                                : CharacterModelAuthenticScale(static_cast<CharacterModel>(modelId));
            WriteF32(rdram, objAddr + 0x110u, s);
            WriteF32(rdram, objAddr + 0x114u, s);
            WriteF32(rdram, objAddr + 0x118u, s);
        }

        // Captures original plXX.dat [0..2] span before any work, and guarantees plXX.dat[0..1]
        // holds 100% pristine Gene (healing any legacy pre-DLC save state where GodlyHandMan or
        // another model had been written in-place into pl00.dat!).
        bool EnsureCleanGeneInPlDat(uint8_t *rdram, uint32_t datPtr, bool allowSyncLoad,
                                    uint32_t &outMdAddr, uint32_t &outTm3Addr)
        {
            uint32_t o0 = 0, o1 = 0, sStart = 0, sEnd = 0;
            if (!InspectPlDatSpan(rdram, datPtr, o0, o1, sStart, sEnd))
                return false;

            if (IsOriginalGeneScr(rdram, datPtr + o1))
            {
                // Pristine Gene already in plXX.dat -> capture clean backup once!
                if (g_plDatBackup.datPtr != datPtr || g_plDatBackup.origSpanBytes.empty())
                {
                    g_plDatBackup.datPtr = datPtr;
                    g_plDatBackup.tm3Off = o0;
                    g_plDatBackup.mdOff = o1;
                    g_plDatBackup.spanStart = sStart;
                    g_plDatBackup.spanEnd = sEnd;
                    g_plDatBackup.origSpanBytes.assign(rdram + datPtr + sStart, rdram + datPtr + sEnd);
                    std::fprintf(stderr,
                                 "[char-mod] captured pristine Gene plXX.dat @ 0x%08x span=[0x%x..0x%x) (%u B)\n",
                                 datPtr, sStart, sEnd, sEnd - sStart);
                    std::fflush(stderr);
                }
                outTm3Addr = datPtr + o0;
                outMdAddr = datPtr + o1;
                return true;
            }

            // Legacy poisoned save state detected: pl00.dat[1] is NOT Gene! Heal it cleanly!
            const uint32_t spanBudget = sEnd - sStart;
            if (g_plDatBackup.datPtr == datPtr && g_plDatBackup.origSpanBytes.size() == spanBudget)
            {
                std::memcpy(rdram + datPtr + sStart, g_plDatBackup.origSpanBytes.data(), spanBudget);
                WriteU32(rdram, datPtr + 4u, g_plDatBackup.tm3Off);
                WriteU32(rdram, datPtr + 8u, g_plDatBackup.mdOff);
                outTm3Addr = datPtr + g_plDatBackup.tm3Off;
                outMdAddr = datPtr + g_plDatBackup.mdOff;
                std::fprintf(stderr, "[char-mod] healed poisoned pl00.dat @ 0x%08x from RAM backup\n", datPtr);
                std::fflush(stderr);
                return true;
            }

            const NativeCharacterAssets *gene = IsoModelGetAssets(CharacterModel::Gene, allowSyncLoad);
            if (!gene || !gene->valid)
                return false;
            const uint32_t tm3Off = sStart;
            // NOTE: In pl00.dat, o0 is 16-byte aligned and o0 + tm3.size == o1, o1 + md.size == o2
            // to the exact byte! Do NOT round up to 64 bytes or mdOff + md.size will exceed sEnd!
            const uint32_t mdOff = tm3Off + static_cast<uint32_t>(gene->tm3Data.size());
            if (mdOff + static_cast<uint32_t>(gene->mdData.size()) > sEnd)
            {
                std::fprintf(stderr,
                             "[char-mod] WARNING: EnsureCleanGeneInPlDat span too small "
                             "(sStart=0x%x sEnd=0x%x span=%u need=%zu)\n",
                             sStart, sEnd, sEnd - sStart,
                             gene->tm3Data.size() + gene->mdData.size());
                std::fflush(stderr);
                return false;
            }
            std::memcpy(rdram + datPtr + tm3Off, gene->tm3Data.data(), gene->tm3Data.size());
            std::memcpy(rdram + datPtr + mdOff, gene->mdData.data(), gene->mdData.size());
            WriteU32(rdram, datPtr + 4u, tm3Off);
            WriteU32(rdram, datPtr + 8u, mdOff);
            g_plDatBackup.datPtr = datPtr;
            g_plDatBackup.tm3Off = tm3Off;
            g_plDatBackup.mdOff = mdOff;
            g_plDatBackup.spanStart = sStart;
            g_plDatBackup.spanEnd = sEnd;
            g_plDatBackup.origSpanBytes.assign(rdram + datPtr + sStart, rdram + datPtr + sEnd);
            outTm3Addr = datPtr + tm3Off;
            outMdAddr = datPtr + mdOff;
            std::fprintf(stderr,
                         "[char-mod] healed legacy poisoned pl00.dat @ 0x%08x from ISO Gene (tm3=%zuB md=%zuB)\n",
                         datPtr, gene->tm3Data.size(), gene->mdData.size());
            std::fflush(stderr);
            return true;
        }

        // Safely frees any previously allocated legacy Heap fallback blocks (never touches
        // the Protected Partition or an already-reset Heap).
        void FreeLegacyFallbackArena(uint8_t *rdram, void *ctx, void *runtime)
        {
            if (g_fallbackBlocks.empty())
                return;
            if (g_fnHeapFree && ctx && runtime)
            {
                for (const auto &blk : g_fallbackBlocks)
                {
                    if (blk.addr != 0u && blk.ownerHeap != 0u && ValidRdram(blk.addr - 0x20u, 0x20u))
                    {
                        const uint32_t ownerHeap = ReadU32(rdram, blk.addr - 0x20u);
                        if (ownerHeap == blk.ownerHeap)
                        {
                            CallGuestFn(g_fnHeapFree, kFnHeapFree, rdram, ctx, runtime, ownerHeap, blk.addr);
                        }
                    }
                }
            }
            g_fallbackBlocks.clear();
        }

        // Walks a God Hand cHeap singly-linked block list to report free capacity (read-only diagnostic).
            // Verify `userPtr` is genuinely a live allocated block inside `heapStruct`'s doubly-linked list.
        // Prevents any possibility of double-free or stale-pointer reuse across room resets & Quick Loads!
        bool IsBlockLiveInHeap(const uint8_t *rdram, uint32_t heapStruct, uint32_t userPtr)
        {
            if (!rdram || heapStruct == 0u || userPtr < 0x1020u || !ValidRdram(heapStruct, 16u))
                return false;
            const uint32_t targetNode = userPtr - 0x20u;
            uint32_t node = ReadU32(rdram, heapStruct);
            for (uint32_t i = 0; i < 4096u && ValidRdram(node, 0x20u); ++i)
            {
                if (node == targetNode)
                    return ReadU32(rdram, node + 0x04u) != 0u && ReadU32(rdram, node + 0x00u) == heapStruct;
                const uint32_t next = ReadU32(rdram, node + 0x08u);
                if (next == 0u || next == node)
                    break;
                node = next;
            }
            return false;
        }

        void RemoveSpilledRecord(std::vector<SpilledHeapBlock> &vec, uint32_t addr)
        {
            for (size_t i = 0; i < vec.size(); ++i)
            {
                if (vec[i].addr == addr)
                {
                    vec[i] = vec.back();
                    vec.pop_back();
                    return;
                }
            }
        }

        bool IsSpilledRecord(const std::vector<SpilledHeapBlock> &vec, uint32_t addr)
        {
            for (const auto &b : vec)
            {
                if (b.addr == addr)
                    return true;
            }
            return false;
        }

        void PruneDeadSpilledRecords(const uint8_t *rdram, std::vector<SpilledHeapBlock> &vec)
        {
            for (size_t i = 0; i < vec.size();)
            {
                if (!IsBlockLiveInHeap(rdram, vec[i].ownerHeap, vec[i].addr))
                {
                    vec[i] = vec.back();
                    vec.pop_back();
                }
                else
                {
                    ++i;
                }
            }
        }

        void InspectHeapFree(const uint8_t *rdram, uint32_t heapStruct,
                             uint32_t &outNodes, uint32_t &outMaxFree, uint32_t &outTotFree)
        {
            outNodes = 0u;
            outMaxFree = 0u;
            outTotFree = 0u;
            if (!rdram || !ValidRdram(heapStruct, 16u))
                return;
            uint32_t node = ReadU32(rdram, heapStruct);
            for (uint32_t i = 0; i < 4096u && ValidRdram(node, 0x20u); ++i)
            {
                ++outNodes;
                const uint32_t gap = ReadU32(rdram, node + 0x0cu);
                if (gap < kRdramSize)
                {
                    if (gap > outMaxFree) outMaxFree = gap;
                    outTotFree += gap;
                }
                const uint32_t next = ReadU32(rdram, node + 0x08u);
                if (next == 0u || next == node)
                    break;
                node = next;
            }
        }

        // Enforces Capcom's exact cHeap free-gap invariant (SLUS_215.03 0x2a9498..0x2a96b8):
        //   - For non-tail nodes: gap == next - (node + blockSize)
        //   - For the tail node:  gap == (heapHead + heapTotalSize) - (node + blockSize)
        // Repairs any inflated/corrupted node->gap (e.g. from legacy double-frees in saved states)
        // so cHeap_allocFirstFit can NEVER allocate past a heap's physical boundary into the adjacent
        // heap (specifically protecting Heap 2's head at 0x011c0000 & v4c30 at 0x011c0040 from Heap 3!).
        uint32_t SanitizeAndRepairHeap(uint8_t *rdram, uint32_t heapStruct, const char *reason)
        {
            if (!rdram || !ValidRdram(heapStruct, 12u))
                return 0u;
            const uint32_t head = ReadU32(rdram, heapStruct + 0x00u);
            const uint32_t totalSize = ReadU32(rdram, heapStruct + 0x04u);
            if (!ValidRdram(head, 0x20u) || totalSize < 0x20u || totalSize > kRdramSize ||
                head > kRdramSize - totalSize)
                return 0u;
            const uint32_t heapEnd = head + totalSize;

            uint32_t repaired = 0u;
            uint32_t node = head;
            for (uint32_t i = 0; i < 4096u && ValidRdram(node, 0x20u); ++i)
            {
                if (node < head || node >= heapEnd)
                    break;
                const uint32_t next = ReadU32(rdram, node + 0x08u);
                const uint32_t gap = ReadU32(rdram, node + 0x0cu);
                const uint32_t bsz = ReadU32(rdram, node + 0x10u);
                if (bsz < 0x20u || node > heapEnd - bsz)
                    break;
                const uint32_t nodeEnd = node + bsz;
                uint32_t trueGap = 0u;
                if (next == 0u)
                {
                    trueGap = (heapEnd >= nodeEnd) ? (heapEnd - nodeEnd) : 0u;
                }
                else if (next >= nodeEnd && next < heapEnd)
                {
                    trueGap = next - nodeEnd;
                }
                else
                {
                    break;
                }
                if (gap != trueGap)
                {
                    WriteU32(rdram, node + 0x0cu, trueGap);
                    ++repaired;
                    std::fprintf(stderr,
                                 "[char-mod] heap-repair(%s): heap=0x%08x node=0x%08x bsz=0x%x gap 0x%x -> 0x%x (end=0x%08x)\n",
                                 reason ? reason : "?", heapStruct, node, bsz, gap, trueGap, heapEnd);
                    std::fflush(stderr);
                }
                if (next == 0u || next == node)
                    break;
                node = next;
            }
            return repaired;
        }

        // Allocates `size` bytes (64-byte aligned) from Heap 2 / Default / Heap 0 ONLY
        // (NEVER sound-only Heap 1 or subscreen Heap 3!) for legacy pre-partition save states.
        // Temporarily clears bit 0x00080000 in 0x00747a34 around this synchronous GameThread call.
        uint32_t AllocLegacyFromAnyHeap(uint8_t *rdram, void *ctx, void *runtime,
                                        uint32_t size, uint32_t &outOwnerHeap)
        {
            outOwnerHeap = 0u;
            if (!ctx || !runtime || size == 0u || (!g_fnHeapAllocDirect && !g_fnHeapAlloc))
                return 0u;
            const uint32_t defHeap = ReadU32(rdram, kAddrDefaultHeapPtr);
            const uint32_t candidates[3] = {
                kAddrHeap2Struct,
                (defHeap != 0x00754210u && defHeap != 0x00754230u) ? defHeap : 0u,
                0x00754200u};
            const uint32_t prevLock = ReadU32(rdram, kAddrHeapLockFlags);
            if (prevLock & 0x00080000u)
                WriteU32(rdram, kAddrHeapLockFlags, prevLock & ~0x00080000u);
            uint32_t result = 0u;
            for (int hi = 0; hi < 3; ++hi)
            {
                const uint32_t hp = candidates[hi];
                if (!ValidRdram(hp, 16u))
                    continue;
                bool dup = false;
                for (int pj = 0; pj < hi; ++pj)
                {
                    if (candidates[pj] == hp) { dup = true; break; }
                }
                if (dup)
                    continue;
                uint32_t alloc = 0u;
                if (g_fnHeapAllocDirect)
                {
                    alloc = CallGuestFn(g_fnHeapAllocDirect, kFnHeapAllocDirect,
                                        rdram, ctx, runtime, hp, size, 64u);
                }
                else if (g_fnHeapAlloc)
                {
                    alloc = CallGuestFn(g_fnHeapAlloc, kFnHeapAlloc,
                                        rdram, ctx, runtime, size, 64u, hp);
                }
                if (ValidRdram(alloc, size))
                {
                    outOwnerHeap = hp;
                    result = alloc;
                    break;
                }
            }
            if (prevLock & 0x00080000u)
                WriteU32(rdram, kAddrHeapLockFlags, prevLock);
            return result;
        }

        // Stages a complete, self-contained DLC character package (TM3 + SCR/MDB + full combat moveset
        // + all 69+ slot MOT overrides + Circle gags + 4KB Bank 3 Roulette native text) into the
        // dedicated 1.0 MB Protected PS2 DLC Partition [0x01efb000..0x01ffb000), leaving Gene's
        // pl00.dat 100% UNTOUCHED! Falls back to ONE unified Heap 2 block ONLY when loading a
        // legacy pre-partition save state (clearing the draw-lock bit around the synchronous
        // GameThread alloc so Quick Load / live switch NEVER drops MOTs!).
        bool StageDlcPackage(uint8_t *rdram, void *ctx, void *runtime,
                             uint32_t datPtr, int modelId, bool allowSyncLoad)
        {
            if (modelId <= 0)
            {
                ClearBoundMoves();
                g_customRouletteMsgAddr.fill(0u);
                g_customRouletteMsgModel = 0;
                g_rouletteTextBase = 0u;
                g_allyProxyAddr = 0u;
                g_summonSetParamAddr = 0u;
                g_dlcStagedModel = 0;
                FreeLegacyFallbackArena(rdram, ctx, runtime);
                return true;
            }

            // Always index pl00.dat's MOT slots whenever datPtr is a valid gameplay plXX.dat!
            uint32_t o0 = 0, o1 = 0, sStart = 0, sEnd = 0;
            const bool isPlDat = InspectPlDatSpan(rdram, datPtr, o0, o1, sStart, sEnd);
            if (isPlDat)
                BuildPl00MotSlotIndex(rdram, datPtr);

            // Fast path: already cleanly staged and verified in PS2 RDRAM for this exact DLC character!
            if (IsDlcPackageLiveFor(rdram, modelId))
            {
                if (isPlDat)
                    g_boundMovesDatPtr = datPtr;
                return true;
            }

            const auto cm = static_cast<CharacterModel>(modelId);
            const NativeCharacterAssets *assets = IsoModelGetAssets(cm, allowSyncLoad);
            if (!assets || !assets->valid)
                return false;

            auto fnvHash = [](const std::vector<uint8_t> &v) -> uint64_t {
                uint64_t h = 14695981039346656037ull;
                for (uint8_t b : v)
                {
                    h ^= b;
                    h *= 1099511628211ull;
                }
                return h ^ (static_cast<uint64_t>(v.size()) << 32u);
            };

            const uint32_t tm3Sz = AlignUp32(static_cast<uint32_t>(assets->tm3Data.size()), 64u);
            const uint32_t mdSz = AlignUp32(static_cast<uint32_t>(assets->mdData.size()), 64u);

            std::unordered_map<uint64_t, uint32_t> uniqueMotSizes;
            uint32_t moveBytes = 0u;
            auto accountMot = [&](const std::vector<uint8_t> &mot) {
                if (mot.empty()) return;
                const uint64_t mh = fnvHash(mot);
                if (uniqueMotSizes.find(mh) == uniqueMotSizes.end())
                {
                    const uint32_t msz = AlignUp32(static_cast<uint32_t>(mot.size()), 64u);
                    uniqueMotSizes[mh] = msz;
                    moveBytes += msz;
                }
            };
            for (const auto &m : assets->moveset)
            {
                if (m.usesNativeMot && !m.motData.empty() && !m.seqData.empty())
                {
                    accountMot(m.motData);
                    moveBytes += AlignUp32(static_cast<uint32_t>(m.seqData.size()), 64u);
                    if (!m.seqDataNormal.empty())
                        moveBytes += AlignUp32(static_cast<uint32_t>(m.seqDataNormal.size()), 64u);
                    if (!m.seqDataUnleashed.empty())
                        moveBytes += AlignUp32(static_cast<uint32_t>(m.seqDataUnleashed.size()), 64u);
                }
            }
            for (const auto &ov : assets->slotMotOverrides)
                accountMot(ov.motData);
            if (!assets->circleGags.empty())
            {
                moveBytes += kCircleStagingSize * 2u;
                for (const auto &g : assets->circleGags)
                    moveBytes += AlignUp32(static_cast<uint32_t>(g.motData.size()), 64u);
            }

            const bool needRouletteText = (cm == CharacterModel::GodlyHandMan ||
                                           cm == CharacterModel::Summoner ||
                                           false);
            const uint32_t rouletteBytes = needRouletteText ? 4096u : 0u;
            const bool needSummonerScratch = (cm == CharacterModel::Summoner || false);
            const uint32_t summonerScratchBytes = needSummonerScratch ? kSummonerScratchSize : 0u;
            const uint32_t totalNeeded = AlignUp32(
                sizeof(DlcPartitionHeader) + tm3Sz + mdSz + moveBytes + rouletteBytes + summonerScratchBytes + 256u, 64u);

            // Region allocator: uses our unified 1.0 MB Protected PS2 Partition [0x01efb000..0x01ffb000)
            // on every fresh boot/stage; on legacy pre-partition save states, tries ONE unified cHeap
            // block first and transparently falls back to clean multi-chunk cHeap allocations if the
            // legacy heap is fragmented (so ZERO MOTs are ever dropped and pl00.dat stays 100% pristine!).
            struct StagingArena
            {
                uint32_t base = 0;
                uint32_t cursor = 0;
                uint32_t end = 0;
                uint32_t allocBytes(uint32_t sz)
                {
                    const uint32_t al = (sz + 63u) & ~63u;
                    if (cursor + al <= end)
                    {
                        const uint32_t p = cursor;
                        cursor += al;
                        return p;
                    }
                    return 0u;
                }
            };
            std::vector<StagingArena> arenas;
            bool usingProtected = false;

            const uint32_t usableDlcPart = kDlcPartitionSize - 0x80u; // Keep last 128B for CJSA + VEXA Quick Save slots
            if (IsProtectedDlcPartitionActive(rdram) && totalNeeded <= usableDlcPart)
            {
                FreeLegacyFallbackArena(rdram, ctx, runtime);
                arenas.push_back(StagingArena{kDlcPartitionBase, kDlcPartitionBase, kDlcPartitionBase + usableDlcPart});
                usingProtected = true;
            }
            else
            {
                FreeLegacyFallbackArena(rdram, ctx, runtime);
                uint32_t ownerHp = 0u;
                const uint32_t unified = AllocLegacyFromAnyHeap(rdram, ctx, runtime, totalNeeded, ownerHp);
                if (unified != 0u)
                {
                    g_fallbackBlocks.push_back(FallbackHeapBlock{unified, totalNeeded, ownerHp});
                    arenas.push_back(StagingArena{unified, unified, unified + totalNeeded});
                }
                else
                {
                    // Fragmented legacy heap: split cleanly into 3-4 smaller cHeap blocks:
                    //   Block 0: Header + TM3
                    //   Block 1: SCR/MDB
                    //   Block 2+: Moveset + Slot MOTs + Roulette in <= 256 KB chunks!
                    const uint32_t b0Sz = AlignUp32(sizeof(DlcPartitionHeader) + tm3Sz + 64u, 64u);
                    const uint32_t b1Sz = AlignUp32(mdSz + 64u, 64u);
                    const uint32_t remNeed = AlignUp32(moveBytes + rouletteBytes + summonerScratchBytes + 512u, 64u);
                    uint32_t o0 = 0, o1 = 0;
                    const uint32_t a0 = AllocLegacyFromAnyHeap(rdram, ctx, runtime, b0Sz, o0);
                    const uint32_t a1 = (a0 != 0u) ? AllocLegacyFromAnyHeap(rdram, ctx, runtime, b1Sz, o1) : 0u;
                    if (a0 != 0u && a1 != 0u)
                    {
                        g_fallbackBlocks.push_back(FallbackHeapBlock{a0, b0Sz, o0});
                        g_fallbackBlocks.push_back(FallbackHeapBlock{a1, b1Sz, o1});
                        arenas.push_back(StagingArena{a0, a0, a0 + b0Sz});
                        arenas.push_back(StagingArena{a1, a1, a1 + b1Sz});

                        uint32_t remLeft = remNeed;
                        for (int ci = 0; ci < 6 && remLeft > 0u; ++ci)
                        {
                            uint32_t trySz = remLeft;
                            uint32_t ac = 0u, oc = 0u;
                            while (trySz >= 32768u)
                            {
                                ac = AllocLegacyFromAnyHeap(rdram, ctx, runtime, trySz, oc);
                                if (ac != 0u)
                                    break;
                                trySz = AlignUp32(trySz / 2u, 64u);
                            }
                            if (ac == 0u)
                                break;
                            g_fallbackBlocks.push_back(FallbackHeapBlock{ac, trySz, oc});
                            arenas.push_back(StagingArena{ac, ac, ac + trySz});
                            remLeft = (trySz >= remLeft) ? 0u : (remLeft - trySz);
                        }
                    }
                    else
                    {
                        if (a0 != 0u) g_fallbackBlocks.push_back(FallbackHeapBlock{a0, b0Sz, o0});
                        if (a1 != 0u) g_fallbackBlocks.push_back(FallbackHeapBlock{a1, b1Sz, o1});
                        FreeLegacyFallbackArena(rdram, ctx, runtime);
                    }
                }
            }

            if (arenas.empty())
            {
                if (g_stageErrLogCount < 6u)
                {
                    ++g_stageErrLogCount;
                    uint32_t n2, m2, t2, n0, m0, t0, n1, m1, t1, n3, m3, t3;
                    InspectHeapFree(rdram, 0x00754220u, n2, m2, t2);
                    InspectHeapFree(rdram, 0x00754200u, n0, m0, t0);
                    InspectHeapFree(rdram, 0x00754210u, n1, m1, t1);
                    InspectHeapFree(rdram, 0x00754230u, n3, m3, t3);
                    std::fprintf(stderr,
                                 "[char-mod] ERROR: unable to acquire DLC staging (%u B) for %s "
                                 "(prot=%d fnDir=%d fnWrap=%d lock=0x%08x | "
                                 "h2[n=%u max=%u tot=%u] h0[n=%u max=%u tot=%u] "
                                 "h1[n=%u max=%u tot=%u] h3[n=%u max=%u tot=%u])\n",
                                 totalNeeded, assets->name.c_str(),
                                 IsProtectedDlcPartitionActive(rdram) ? 1 : 0,
                                 g_fnHeapAllocDirect ? 1 : 0, g_fnHeapAlloc ? 1 : 0,
                                 ReadU32(rdram, kAddrHeapLockFlags),
                                 n2, m2, t2, n0, m0, t0, n1, m1, t1, n3, m3, t3);
                    std::fflush(stderr);
                }
                return false;
            }
            g_stageErrLogCount = 0u;

            auto allocFromArenas = [&](uint32_t bytes) -> uint32_t {
                for (auto &ar : arenas)
                {
                    const uint32_t p = ar.allocBytes(bytes);
                    if (p != 0u && ValidRdram(p, bytes))
                        return p;
                }
                return 0u;
            };

            ClearBoundMoves();
            g_customRouletteMsgAddr.fill(0u);
            g_customRouletteMsgModel = 0;
            g_rouletteTextBase = 0u;
            g_allyProxyAddr = 0u;
            g_summonSetParamAddr = 0u;

            // Reserve 64-byte DLC Partition Header at arenas[0].base
            const uint32_t headerBase = allocFromArenas(sizeof(DlcPartitionHeader));
            if (headerBase == 0u)
                return false;

            // 1. Stage TM3 + SCR/MDB (shared cleanly by BOTH gameplay pl00 AND cutscene elXX!)
            const uint32_t tm3Addr = allocFromArenas(tm3Sz);
            const uint32_t mdAddr = allocFromArenas(mdSz);
            if (tm3Addr == 0u || mdAddr == 0u)
            {
                FreeLegacyFallbackArena(rdram, ctx, runtime);
                return false;
            }
            std::memcpy(rdram + tm3Addr, assets->tm3Data.data(), assets->tm3Data.size());
            std::memcpy(rdram + mdAddr, assets->mdData.data(), assets->mdData.size());

            // 2. Stage full deduplicated combat moveset + all slot MOT overrides + Circle gags!
            int nativePlaced = 0, gapBound = 0, slotOverridesPlaced = 0;
            uint32_t firstMotAddr = 0u, firstSlotMotAddr = 0u;
            uint32_t movesetBytes = 0u;
            std::unordered_map<uint64_t, uint32_t> placedMotAddrs;

            auto placeMotDedup = [&](const std::vector<uint8_t> &mot) -> uint32_t {
                if (mot.empty()) return 0u;
                const uint64_t mh = fnvHash(mot);
                auto it = placedMotAddrs.find(mh);
                if (it != placedMotAddrs.end())
                    return it->second;
                const uint32_t motSz = AlignUp32(static_cast<uint32_t>(mot.size()), 64u);
                const uint32_t motAddr = allocFromArenas(motSz);
                if (motAddr != 0u)
                {
                    std::memcpy(rdram + motAddr, mot.data(), mot.size());
                    placedMotAddrs[mh] = motAddr;
                    movesetBytes += motSz;
                    return motAddr;
                }
                return 0u;
            };
            auto placeBlob = [&](const std::vector<uint8_t> &blob) -> uint32_t {
                if (blob.empty()) return 0u;
                const uint32_t sz = AlignUp32(static_cast<uint32_t>(blob.size()), 64u);
                const uint32_t addr = allocFromArenas(sz);
                if (addr != 0u)
                {
                    std::memcpy(rdram + addr, blob.data(), blob.size());
                    movesetBytes += sz;
                    return addr;
                }
                return 0u;
            };

            for (const auto &m : assets->moveset)
            {
                if (m.comboId >= kMaxMoveSlotIds || m.comboStep >= 6u)
                    continue;
                BoundMoveSlot &slot = g_boundMoves[m.comboId][m.comboStep];
                slot.valid = true;
                slot.baseSkillId = m.baseSkillId;
                slot.usesNativeMot = false;
                slot.label = m.label;

                if (m.usesNativeMot && !m.motData.empty() && !m.seqData.empty())
                {
                    const uint32_t motAddr = placeMotDedup(m.motData);
                    const uint32_t seqAddr = (motAddr != 0u) ? placeBlob(m.seqData) : 0u;
                    if (motAddr != 0u && seqAddr != 0u)
                    {
                        const uint32_t seqNormAddr = placeBlob(m.seqDataNormal);
                        const uint32_t seqUnlAddr = placeBlob(m.seqDataUnleashed);
                        slot.usesNativeMot = true;
                        slot.motRdramAddr = motAddr;
                        slot.motSize = static_cast<uint32_t>(m.motData.size());
                        slot.seqRdramAddr = seqAddr;
                        slot.seqNormalRdramAddr = (seqNormAddr != 0u) ? seqNormAddr : seqAddr;
                        slot.seqUnleashedRdramAddr = (seqUnlAddr != 0u) ? seqUnlAddr : slot.seqNormalRdramAddr;
                        if (firstMotAddr == 0u)
                            firstMotAddr = motAddr;
                        ++nativePlaced;
                        continue;
                    }
                }
                ++gapBound;
            }

            for (const auto &ov : assets->slotMotOverrides)
            {
                const uint32_t motAddr = placeMotDedup(ov.motData);
                if (motAddr != 0u)
                {
                    g_boundSlotMots[ov.pl00Slot] = BoundSlotMot{
                        motAddr, static_cast<uint32_t>(ov.motData.size()), ov.flags, ov.label};
                    if (firstSlotMotAddr == 0u)
                        firstSlotMotAddr = motAddr;
                    ++slotOverridesPlaced;
                }
            }

            if (!assets->circleGags.empty())
            {
                const uint32_t stg = allocFromArenas(kCircleStagingSize * 2u);
                if (stg != 0u)
                {
                    g_circleStagingMotAddr[0] = stg;
                    g_circleStagingMotAddr[1] = stg + kCircleStagingSize;
                    std::memset(rdram + stg, 0, kCircleStagingSize * 2u);
                    movesetBytes += kCircleStagingSize * 2u;

                    for (const auto &g : assets->circleGags)
                    {
                        if (g_boundCircleGagCount >= kMaxBoundCircleGags || g.motData.empty() ||
                            g.motData.size() > kCircleStagingSize)
                            continue;
                        const uint32_t gAddr = placeBlob(g.motData);
                        if (gAddr != 0u)
                        {
                            BoundCircleGag &bg = g_boundCircleGags[g_boundCircleGagCount++];
                            bg.valid = true;
                            bg.kind = g.kind;
                            bg.motRdramAddr = gAddr;
                            bg.motSize = static_cast<uint32_t>(g.motData.size());
                            bg.label = g.label;
                        }
                    }
                }
            }

            // 3. Stage Bank 3 Roulette Native Glyph Table [0x30d1..0x30ef]
            uint32_t rouletteBase = 0u;
            if (needRouletteText)
            {
                const bool isVex = (cm == CharacterModel::Summoner);
                rouletteBase = allocFromArenas(4096u);
                if (rouletteBase != 0u)
                {
                    std::memset(rdram + rouletteBase, 0, 4096u);
                    uint32_t rCur = rouletteBase;
                    const uint32_t rEnd = rouletteBase + 4096u;
                    for (uint32_t i = 0; i < kGodlyHandManRouletteCount; ++i)
                    {
                        size_t len = 0;
                        const uint16_t *glyphs = isVex ? GetSummonerRouletteMsg(i, len)
                                                       : GetGodlyHandManRouletteMsg(i, len);
                        const uint32_t bytes = static_cast<uint32_t>(len * sizeof(uint16_t));
                        if (glyphs && bytes > 0u && rCur + bytes <= rEnd)
                        {
                            std::memcpy(rdram + rCur, glyphs, bytes);
                            g_customRouletteMsgAddr[i] = rCur;
                            rCur = AlignUp32(rCur + bytes, 4u);
                        }
                    }
                    g_rouletteTextBase = rouletteBase;
                    g_customRouletteMsgModel = modelId;
                }
            }

            // 3b. Stage Vex's 8 KB Shadow-Target cPl Proxy (0x1800 B) + SetParam Scratch (0x800 B)
            if (needSummonerScratch)
            {
                const uint32_t scratch = allocFromArenas(kSummonerScratchSize);
                if (scratch != 0u)
                {
                    std::memset(rdram + scratch, 0, kSummonerScratchSize);
                    g_allyProxyAddr = scratch;
                    g_summonSetParamAddr = scratch + 0x1800u;
                }
            }

            uint32_t usedBytes = 0u, capBytes = 0u;
            for (const auto &ar : arenas)
            {
                usedBytes += (ar.cursor - ar.base);
                capBytes += (ar.end - ar.base);
            }

            // 4. Write validated 64-byte DLC Partition Header
            ++g_dlcStagedGen;
            DlcPartitionHeader hdr{};
            std::memcpy(hdr.magic, kDlcHeaderMagic, 8u);
            hdr.modelId = static_cast<uint32_t>(modelId);
            hdr.generation = g_dlcStagedGen;
            hdr.tm3Addr = tm3Addr;
            hdr.tm3Size = static_cast<uint32_t>(assets->tm3Data.size());
            hdr.mdAddr = mdAddr;
            hdr.mdSize = static_cast<uint32_t>(assets->mdData.size());
            hdr.movesetBase = firstMotAddr;
            hdr.movesetBytes = movesetBytes;
            hdr.rouletteTextBase = rouletteBase;
            hdr.totalBytes = usedBytes;
            hdr.firstMotAddr = firstMotAddr;
            hdr.firstSlotMotAddr = firstSlotMotAddr;
            std::memcpy(rdram + headerBase, &hdr, sizeof(hdr));

            g_dlcArenaBase = headerBase;
            g_dlcArenaCap = capBytes;
            g_dlcUsingProtected = usingProtected;
            g_dlcStagedModel = modelId;
            g_dlcTm3Addr = tm3Addr;
            g_dlcMdAddr = mdAddr;
            g_dlcMdSize = static_cast<uint32_t>(assets->mdData.size());
            g_boundMovesModel = modelId;
            g_boundMovesDatPtr = isPlDat ? datPtr : 0u;

            std::fprintf(stderr,
                         "[char-mod] DLC STAGED (%s, blocks=%zu @ 0x%08x, %u/%u B): %s (id=%d) tm3=0x%08x(%zuB) md=0x%08x(%zuB) "
                         "moveset(native=%d,gap=%d,slotMots=%d/%zu,circleGags=%d,roulette=%s) [pl00.dat UNTOUCHED]\n",
                         usingProtected ? "PROTECTED-1MB" : "LEGACY-HEAP",
                         arenas.size(), headerBase, usedBytes, capBytes,
                         assets->name.c_str(), modelId,
                         tm3Addr, assets->tm3Data.size(),
                         mdAddr, assets->mdData.size(),
                         nativePlaced, gapBound, slotOverridesPlaced, assets->slotMotOverrides.size(),
                         g_boundCircleGagCount, rouletteBase ? "OK" : "none");
            std::fflush(stderr);
            return true;
        }

        // Validates that `mdPtr` contains a well-formed scr\0 container with at least 1 valid mdb node
        // BEFORE we tear down live meshes (prevents ever leaving an actor invisible/vanished!).
        bool ValidateScrBeforeSwap(const uint8_t *rdram, uint32_t mdPtr, uint32_t tm3Ptr, uint16_t &outNodeCount)
        {
            outNodeCount = 0u;
            if (!ValidRdram(mdPtr, 0x20u) || !ValidRdram(tm3Ptr, 0x20u))
                return false;
            if (std::memcmp(rdram + mdPtr, "scr\0", 4) != 0)
                return false;
            const uint16_t nodeCount = ReadU16(rdram, mdPtr + 8u);
            if (nodeCount == 0u || nodeCount > 64u)
                return false;
            bool hasValidNode = false;
            for (uint16_t i = 0; i < nodeCount; ++i)
            {
                const uint32_t nOff = ReadU32(rdram, mdPtr + 0x10u + i * 4u);
                const uint32_t nodePtr = mdPtr + nOff;
                if (!ValidRdram(nodePtr, 0x70u))
                    continue;
                const int32_t mRel = ReadI32(rdram, nodePtr);
                const uint32_t mdbPtr = static_cast<uint32_t>(static_cast<int64_t>(nodePtr) + mRel);
                if (ValidRdram(mdbPtr, 0x30u))
                {
                    hasValidNode = true;
                    break;
                }
            }
            if (!hasValidNode)
                return false;
            outNodeCount = nodeCount;
            return true;
        }

        // Walks a live cModel's mesh linked list (obj+0x25c -> mesh+0x404) and verifies every
        // mesh has a valid VIF display list (mesh+0x408) and SCR node pointer (mesh+0x414)
        // matching the target mdPtr/tm3Ptr/nodeCount. Used to avoid unnecessary teardown/rebuild
        // on Quick Load when the save state ALREADY holds an intact live mesh list!
        bool IsLiveMeshListHealthy(const uint8_t *rdram, uint32_t objAddr,
                                   uint32_t mdPtr, uint32_t tm3Ptr,
                                   uint32_t mdSize, uint16_t expectedNodeCount)
        {
            if (!rdram || !ValidRdram(objAddr, 0x310u) || expectedNodeCount == 0u)
                return false;
            if (ReadU32(rdram, objAddr + 0x280u) != mdPtr ||
                ReadU32(rdram, objAddr + 0x284u) != tm3Ptr)
                return false;
            if (ReadU8(rdram, objAddr + 0x2b1u) != expectedNodeCount)
                return false;

            uint32_t cur = ReadU32(rdram, objAddr + 0x25cu);
            uint16_t walked = 0u;
            while (cur != 0u && walked < expectedNodeCount)
            {
                if (!ValidRdram(cur, 0x420u))
                    return false;
                const uint32_t vifPtr = ReadU32(rdram, cur + 0x408u);
                if (!ValidRdram(vifPtr, 0x20u))
                    return false;
                const uint32_t nPtr = ReadU32(rdram, cur + 0x414u);
                if (!ValidRdram(nPtr, 0x70u) || nPtr < mdPtr)
                    return false;
                if (mdSize > 0u && (nPtr + 0x70u > mdPtr + mdSize))
                    return false;
                cur = ReadU32(rdram, cur + 0x404u);
                ++walked;
            }
            return walked == expectedNodeCount && cur == 0u;
        }

        // Rebuilds ONLY the mesh list on a live cPl / cModel WITHOUT freeing/reallocating cParts
        // (keeps cDamageManage pl+0x678 and pl01 pl+0x68c 100% valid -> zero dangling pointers!).
        // Atomic & never-vanish: validates target SCR/MDB before calling cModel_removeMesh,
        // reuses intact live meshes on Quick Load when forceRebuild==false, and verifies live
        // mesh count/head after rebuild (falling back to pristine Gene if rebuild ever fails).
        bool HotSwapLiveModelMeshes(uint8_t *rdram, void *ctx, void *runtime,
                                    uint32_t objAddr, uint32_t datPtr,
                                    int modelId, bool isGameplayPlayer, bool isCutsceneEl = false,
                                    uint32_t origMdPtr = 0u, uint32_t origTm3Ptr = 0u,
                                    bool forceRebuild = false)
        {
            if (g_inHotSwap > 0)
                return false;
            if (!g_fnRemoveMesh || !g_fnAllocMeshSlot || !g_fnBboxInit || !g_fnBboxDtor ||
                !g_fnSetupMesh || !g_fnAddMesh || !g_fnGetMeshByIdx || !g_fnGetMeshByName)
            {
                return false;
            }

            struct SwapGuard { int &c; explicit SwapGuard(int &v) : c(v) { ++c; } ~SwapGuard() { --c; } } guard(g_inHotSwap);

            uint32_t mdPtr = 0u;
            uint32_t tm3Ptr = 0u;
            uint32_t mdSize = 0u;
            if (modelId == 0)
            {
                if (isCutsceneEl)
                {
                    mdPtr = origMdPtr;
                    tm3Ptr = origTm3Ptr;
                }
                else
                {
                    if (!EnsureCleanGeneInPlDat(rdram, datPtr, true, mdPtr, tm3Ptr))
                        return false;
                }
                ClearBoundMoves();
                g_customRouletteMsgAddr.fill(0u);
                g_customRouletteMsgModel = 0;
                g_rouletteTextBase = 0u;
                g_allyProxyAddr = 0u;
                g_summonSetParamAddr = 0u;
                g_dlcStagedModel = 0;
            }
            else
            {
                if (!StageDlcPackage(rdram, ctx, runtime, datPtr, modelId, false))
                    return false;
                mdPtr = g_dlcMdAddr;
                tm3Ptr = g_dlcTm3Addr;
                mdSize = g_dlcMdSize;
            }

            uint16_t nodeCount = 0u;
            if (!ValidateScrBeforeSwap(rdram, mdPtr, tm3Ptr, nodeCount))
                return false;

            auto rebuildFrom = [&](uint32_t useMd, uint32_t useTm3, uint16_t nCnt) -> int {
                uint32_t s6 = 0u;
                if (rdram[useTm3] == 'T' && rdram[useTm3 + 2u] == '3')
                    s6 = (ReadU32(rdram, useTm3 + 0x0cu) == 0u) ? 0x08000000u : 0x04000000u;
                const uint32_t meshFlags = s6 | 0x1080u;
                const uint32_t heapPtr = ReadU32(rdram, objAddr + 0x2c8u);

                bool rmOk = false;
                CallGuestFn(g_fnRemoveMesh, kFnRemoveMesh, rdram, ctx, runtime, objAddr,
                            0, 0, 0, 0, 0, 0, 0x80u, &rmOk);
                WriteU32(rdram, objAddr + 0x280u, useMd);
                WriteU32(rdram, objAddr + 0x284u, useTm3);
                WriteU32(rdram, objAddr + 0x254u, ReadU32(rdram, objAddr + 0x254u) & ~0x00001000u);

                const uint32_t spNow = ReadCtxU32(ctx, kCtxSp);
                const uint32_t tmpBbox = (spNow - 0x40u) & ~0xfu;

                int countAdded = 0;
                for (uint16_t i = 0; i < nCnt; ++i)
                {
                    const uint32_t nOff = ReadU32(rdram, useMd + 0x10u + i * 4u);
                    const uint32_t nodePtr = useMd + nOff;
                    if (!ValidRdram(nodePtr, 0x70u))
                        continue;
                    const int32_t mRel = ReadI32(rdram, nodePtr);
                    const uint32_t mdbPtr = static_cast<uint32_t>(static_cast<int64_t>(nodePtr) + mRel);
                    if (!ValidRdram(mdbPtr, 0x30u))
                        continue;

                    bool allocOk = false;
                    const uint32_t mesh = CallGuestFn(g_fnAllocMeshSlot, kFnAllocMeshSlot, rdram, ctx, runtime,
                                                      0, 0, 0, 0, 0, 0, 0, 0x80u, &allocOk);
                    if (!allocOk || !ValidRdram(mesh, 0x420u))
                        continue;

                    CallGuestFn(g_fnBboxInit, kFnBboxInit, rdram, ctx, runtime, tmpBbox, 0, 0, 0, 0, 0, 0, 0x100u);
                    bool setupDone = false;
                    const uint32_t ok = CallGuestFn(g_fnSetupMesh, kFnSetupMesh, rdram, ctx, runtime,
                                                    mesh, mdbPtr, useTm3, meshFlags, 0u, tmpBbox, heapPtr,
                                                    0x100u, &setupDone);
                    if (!setupDone || ok == 0u || !ValidRdram(ReadU32(rdram, mesh + 0x408u), 0x20u))
                    {
                        CallGuestFn(g_fnBboxDtor, kFnBboxDtor, rdram, ctx, runtime, tmpBbox, 2u, 0, 0, 0, 0, 0, 0x100u);
                        continue;
                    }

                    WriteU32(rdram, mesh + 0x414u, nodePtr);
                    if (ReadU8(rdram, nodePtr + 0x58u) != 0u)
                    {
                        WriteU32(rdram, mesh + 0x380u, ReadU32(rdram, mesh + 0x380u) | 0x20000000u);
                        WriteU32(rdram, objAddr + 0x254u, ReadU32(rdram, objAddr + 0x254u) | 0x20000000u);
                    }
                    const uint32_t nFlags = ReadU32(rdram, nodePtr + 0x34u);
                    if (nFlags & 0x2000u)
                        WriteU32(rdram, mesh + 0x380u, ReadU32(rdram, mesh + 0x380u) | 0x40000000u);
                    rdram[mesh + 0x40cu] = ReadU8(rdram, nodePtr + 0x43u);
                    if (nFlags & 0x00100000u)
                        WriteU32(rdram, mesh + 0x380u, ReadU32(rdram, mesh + 0x380u) | 0x00800000u);
                    if ((nFlags >> 3u) & 1u)
                        WriteU32(rdram, mesh + 0x410u, ReadU32(rdram, mesh + 0x410u) | 0x20000000u);

                    bool addDone = false;
                    CallGuestFn(g_fnAddMesh, kFnAddMesh, rdram, ctx, runtime, objAddr, mesh, tmpBbox,
                                0, 0, 0, 0, 0x100u, &addDone);
                    CallGuestFn(g_fnBboxDtor, kFnBboxDtor, rdram, ctx, runtime, tmpBbox, 2u, 0, 0, 0, 0, 0, 0x100u);

                    if ((nFlags >> 4u) & 1u)
                        WriteU32(rdram, mesh + 0x380u, ReadU32(rdram, mesh + 0x380u) | 0x1u);
                    if (addDone)
                        ++countAdded;
                }
                const uint32_t liveHead = ReadU32(rdram, objAddr + 0x25cu);
                const uint8_t liveCnt = ReadU8(rdram, objAddr + 0x2b1u);
                if (liveHead == 0u || liveCnt == 0u)
                    return 0;
                // Match cModel_setupModel_0x149738 (0x1a4ada4): set mesh-ready flag on model!
                WriteU32(rdram, objAddr + 0x250u, ReadU32(rdram, objAddr + 0x250u) | 0x400u);
                return static_cast<int>(liveCnt);
            };

            int finalModel = modelId;
            bool reusedHealthy = false;
            int added = 0;

            if (!forceRebuild && IsLiveMeshListHealthy(rdram, objAddr, mdPtr, tm3Ptr, mdSize, nodeCount))
            {
                // Save state already holds a healthy live mesh list pointing at the exact same
                // SCR/TM3 addresses! Refresh layer bytes / visibility / flags in-place with zero churn.
                reusedHealthy = true;
                uint32_t cur = ReadU32(rdram, objAddr + 0x25cu);
                while (cur != 0u && ValidRdram(cur, 0x420u))
                {
                    const uint32_t nPtr = ReadU32(rdram, cur + 0x414u);
                    if (ValidRdram(nPtr, 0x70u))
                        rdram[cur + 0x40cu] = ReadU8(rdram, nPtr + 0x43u);
                    if (modelId == static_cast<int>(CharacterModel::GodlyHandMan) ||
                        modelId == static_cast<int>(CharacterModel::Summoner))
                        WriteU32(rdram, cur + 0x380u, ReadU32(rdram, cur + 0x380u) & ~0x1u);
                    cur = ReadU32(rdram, cur + 0x404u);
                }
                WriteU32(rdram, objAddr + 0x250u, ReadU32(rdram, objAddr + 0x250u) | 0x400u);
                added = static_cast<int>(ReadU8(rdram, objAddr + 0x2b1u));
            }
            else
            {
                added = rebuildFrom(mdPtr, tm3Ptr, nodeCount);
            }

            if (added == 0 && modelId != 0)
            {
                // Never leave the character vanished! Immediately fall back to pristine Gene.
                uint32_t fbMd = origMdPtr, fbTm3 = origTm3Ptr;
                if (!isCutsceneEl)
                    EnsureCleanGeneInPlDat(rdram, datPtr, true, fbMd, fbTm3);
                uint16_t fbCnt = 0u;
                if (ValidateScrBeforeSwap(rdram, fbMd, fbTm3, fbCnt))
                {
                    added = rebuildFrom(fbMd, fbTm3, fbCnt);
                    finalModel = 0;
                    std::fprintf(stderr,
                                 "[char-mod] WARNING: mesh build returned 0 for %s -> restored pristine Gene (%d meshes)\n",
                                 CharacterModelName(static_cast<CharacterModel>(modelId)), added);
                    std::fflush(stderr);
                }
            }

            // Refresh pl00's cached mesh pointers (0x1550..0x1574) so Gene's per-frame hand/aura code
            // never dereferences freed meshes and natively animates RH_00/RH_01/LH_00/LH_01 on Demons & Azel!
            if (isGameplayPlayer)
            {
                auto lookup = [&](uint32_t strAddr) -> uint32_t {
                    return CallGuestFn(g_fnGetMeshByName, kFnGetMeshByName, rdram, ctx, runtime, objAddr, strAddr);
                };
                const uint32_t mGh00 = lookup(kAddrMeshNameGh00);
                const uint32_t mGha00 = lookup(kAddrMeshNameGha00);
                const uint32_t mRh00 = lookup(kAddrMeshNameRh00);
                const uint32_t mRh01 = lookup(kAddrMeshNameRh01);
                const uint32_t mRh02 = lookup(kAddrMeshNameRh02);
                const uint32_t mRh03 = lookup(kAddrMeshNameRh03);
                const uint32_t mLh00 = lookup(kAddrMeshNameLh00);
                const uint32_t mLh01 = lookup(kAddrMeshNameLh01);
                const uint32_t mLh02 = lookup(kAddrMeshNameLh02);
                const uint32_t mLh03 = lookup(kAddrMeshNameLh03);

                WriteU32(rdram, objAddr + 0x1550u, mGh00);
                WriteU32(rdram, objAddr + 0x1574u, mGha00);
                WriteU32(rdram, objAddr + 0x1554u, mRh00);
                WriteU32(rdram, objAddr + 0x1558u, mRh01);
                WriteU32(rdram, objAddr + 0x155cu, mRh02);
                WriteU32(rdram, objAddr + 0x1560u, mRh03);
                WriteU32(rdram, objAddr + 0x1564u, mLh00);
                WriteU32(rdram, objAddr + 0x1568u, mLh01);
                WriteU32(rdram, objAddr + 0x156cu, mLh02);
                WriteU32(rdram, objAddr + 0x1570u, mLh03);

                for (uint32_t mh : {mLh00, mLh01, mLh02, mLh03})
                {
                    if (ValidRdram(mh, 0x414u))
                        WriteU32(rdram, mh + 0x410u, ReadU32(rdram, mh + 0x410u) | 0x40000000u);
                }
                if (finalModel == 0)
                {
                    const uint32_t mCort = lookup(kAddrMeshNameCort);
                    if (ValidRdram(mCort, 0x414u))
                        WriteU32(rdram, mCort + 0x410u, ReadU32(rdram, mCort + 0x410u) | 0x40000000u);
                    const uint32_t mZr = lookup(kAddrMeshNameZglabR);
                    if (ValidRdram(mZr, 0x384u))
                        WriteU32(rdram, mZr + 0x380u, ReadU32(rdram, mZr + 0x380u) | 0x1u);
                    const uint32_t mZl = lookup(kAddrMeshNameZglabL);
                    if (ValidRdram(mZl, 0x384u))
                        WriteU32(rdram, mZl + 0x380u, ReadU32(rdram, mZl + 0x380u) | 0x1u);
                }
            }

            EnforceActorScale(rdram, objAddr, finalModel, !isGameplayPlayer);
            RegisterSwappedActor(objAddr, datPtr, origMdPtr, origTm3Ptr,
                                 ReadU16(rdram, objAddr + 0x2feu), finalModel, isGameplayPlayer, isCutsceneEl);

            // Now that live gameplay player meshes point into our isolated DLC Partition (NOT pl00.dat!),
            // proactively heal any legacy poisoned pl00.dat back to pristine Gene so pl00.dat stays
            // 100% clean even if the player creates a new Quick Save while playing a DLC character!
            if (isGameplayPlayer && finalModel > 0 && ValidRdram(datPtr, 0x2000u))
            {
                uint32_t dummyMd = 0u, dummyTm3 = 0u;
                EnsureCleanGeneInPlDat(rdram, datPtr, false, dummyMd, dummyTm3);
            }
            else if (finalModel == 0 && !HasSwappedCutsceneActor())
            {
                FreeLegacyFallbackArena(rdram, ctx, runtime);
            }

            const uint32_t finalHead = ReadU32(rdram, objAddr + 0x25cu);
            const uint8_t finalLiveCnt = ReadU8(rdram, objAddr + 0x2b1u);
            const uint32_t finalVif = ValidRdram(finalHead, 0x420u) ? ReadU32(rdram, finalHead + 0x408u) : 0u;
            std::fprintf(stderr,
                         "[char-mod] LIVE HOT-SWAP %s (%s): %s (id=%d) obj=0x%08x liveMeshes=%u head=0x%08x vif=0x%08x scale=%.2fx moveset=%s\n",
                         reusedHealthy ? "REUSED (HEALTHY MESHES)" : "COMPLETE",
                         isCutsceneEl ? "CUTSCENE" : "GAMEPLAY",
                         CharacterModelName(static_cast<CharacterModel>(finalModel)), finalModel,
                         objAddr, static_cast<unsigned>(finalLiveCnt), finalHead, finalVif,
                         isGameplayPlayer ? CharacterModelAuthenticScale(static_cast<CharacterModel>(finalModel)) : 1.00f,
                         g_movesetEnabled.load(std::memory_order_relaxed) ? "ON" : "OFF");
            std::fflush(stderr);
            return finalHead != 0u && finalLiveCnt > 0u;
        }

        // ------------------------------------------------------------------
        // Hook 0: Arena_init_0x2a9498
        //   Carves our Protected 1.0 MB PS2 DLC Partition [0x01efb000..0x01ffb000)
        //   out of Heap 2 (0x00754220: 0x00e3b000 -> 0x00d3b000) so God Hand NEVER
        //   overwrites or resets DLC character memory across stage/cutscene loads!
        // ------------------------------------------------------------------
        void HookArenaInit(uint8_t *rdram, void *ctx, void *runtime)
        {
            const uint32_t heapStruct = ReadCtxU32(ctx, kCtxA0);
            const uint32_t base = ReadCtxU32(ctx, kCtxA1);
            const uint32_t size = ReadCtxU32(ctx, kCtxA2);
            const bool isHeap2Init = (heapStruct == kAddrHeap2Struct && base == kHeap2Base && size == kHeap2OrigSize);
            if (isHeap2Init)
            {
                WriteCtxU32(ctx, kCtxA2, kHeap2TrimmedSize);
            }

            g_origArenaInit(rdram, ctx, runtime);

            if (g_em20OwnerHeap != 0u && heapStruct == g_em20OwnerHeap)
            {
                g_em20BufAddr = 0u;
                g_em20OwnerHeap = 0u;
            }
            for (int ti = 0; ti < 3; ++ti)
            {
                if (g_allyTm3Heap[ti] != 0u && heapStruct == g_allyTm3Heap[ti])
                {
                    g_allyTm3Addr[ti] = 0u;
                    g_allyTm3Size[ti] = 0u;
                    g_allyTm3Heap[ti] = 0u;
                }
            }

            if (isHeap2Init)
            {
                // Stage/room heap reset: clear transient cutscene actors, stale pl00 MOT index,
                // and any legacy Heap 2 fallback blocks.
                PurgeCutsceneActors();
                g_capeStates.clear();
                RestoreActiveAllyHideScope();
                ResetSummonerTransientState(true);
                g_fallbackBlocks.clear();
                g_stageErrLogCount = 0u;
                g_pl00MotAddrToSlot.clear();
                g_pl00MotIndexDatPtr = 0u;
                if (!g_dlcUsingProtected)
                {
                    g_dlcArenaBase = 0u;
                    g_dlcArenaCap = 0u;
                    g_dlcStagedModel = -1;
                    g_dlcMdSize = 0u;
                    ClearBoundMoves();
                    g_customRouletteMsgAddr.fill(0u);
                    g_customRouletteMsgModel = 0;
                    g_rouletteTextBase = 0u;
                    g_allyProxyAddr = 0u;
                    g_summonSetParamAddr = 0u;
                }
                static uint32_t s_carveLogCount = 0;
                if (s_carveLogCount < 8u)
                {
                    ++s_carveLogCount;
                    std::fprintf(stderr,
                                 "[char-mod] Heap 2 carved: [0x%08x..0x%08x) | PROTECTED 1MB DLC PARTITION [0x%08x..0x%08x) READY\n",
                                 kHeap2Base, kHeap2Base + kHeap2TrimmedSize,
                                 kDlcPartitionBase, kDlcPartitionBase + kDlcPartitionSize);
                    std::fflush(stderr);
                }
            }
        }

        // ------------------------------------------------------------------
        // Lifecycle Hooks: cModel_destroy, cEvent_endPlay, cEvent_freeData
        //   Immediately clean up destroyed/ended actors so stale addresses
        //   are NEVER matched on subsequent allocations or cutscenes!
        // ------------------------------------------------------------------
        void HookModelDestroy(uint8_t *rdram, void *ctx, void *runtime)
        {
            const uint32_t objAddr = ReadCtxU32(ctx, kCtxA0);
            if (objAddr != 0u)
            {
                UnregisterSwappedActor(objAddr);
                UntrackAllyChildObj(objAddr);
            }
            g_origModelDestroy(rdram, ctx, runtime);
        }

        void HookEventEndPlay(uint8_t *rdram, void *ctx, void *runtime)
        {
            PurgeCutsceneActors();
            g_origEventEndPlay(rdram, ctx, runtime);
        }

        void HookEventFreeData(uint8_t *rdram, void *ctx, void *runtime)
        {
            PurgeCutsceneActors();
            g_origEventFreeData(rdram, ctx, runtime);
        }

        // ------------------------------------------------------------------
        // Hook 1: cModel_setupModel_0x149738
        //   Catches BOTH gameplay Gene (pl00..pl11, objId=0x0100) AND cutscene Gene
        //   (el00/el05/el90/el93/el96/elf0/elf2/elf6, objId=0x06xx).
        //   Protected by g_inSetupModel so internal cModel_calcParts calls NEVER
        //   trigger re-entrant HotSwapLiveModelMeshes mid-initialization!
        // ------------------------------------------------------------------
        void HookSetupModel(uint8_t *rdram, void *ctx, void *runtime)
        {
            const uint32_t objAddr = ReadCtxU32(ctx, kCtxA0);
            const uint32_t mdPtr = ReadCtxU32(ctx, kCtxA1);
            const uint32_t tm3Ptr = ReadCtxU32(ctx, kCtxA2);
            const uint16_t objId = ReadU16(rdram, objAddr + 0x2feu);
            const uint32_t datPtr = ReadU32(rdram, objAddr + 0x304u);
            const int desired = g_desiredModel.load(std::memory_order_acquire);

            const bool isGameplayPl = (objId == 0x0100u);
            const bool isCutsceneEl = IsCutsceneGeneBodyObjId(objId);
            const bool isSamePlDat = (!isCutsceneEl && datPtr != 0u && datPtr == g_plDatBackup.datPtr);
            const bool isGenePlModel = isGameplayPl || isSamePlDat || (!isCutsceneEl && IsOriginalGeneScr(rdram, mdPtr));

            if ((objId & 0xff00u) == 0x0600u && g_cutsceneSetupDiagCount < 24u)
            {
                ++g_cutsceneSetupDiagCount;
                std::fprintf(stderr,
                             "[char-mod] cutscene setupModel seen: obj=0x%08x objId=0x%04x dat=0x%08x md=0x%08x (body=%d addon=%d headScr=%d)\n",
                             objAddr, objId, datPtr, mdPtr,
                             isCutsceneEl ? 1 : 0,
                             IsCutsceneGeneAddonObjId(objId) ? 1 : 0,
                             IsCutsceneGeneHeadScr(rdram, mdPtr) ? 1 : 0);
                std::fflush(stderr);
            }

            struct SetupGuard { int &c; explicit SetupGuard(int &v) : c(v) { ++c; } ~SetupGuard() { --c; } } guard(g_inSetupModel);

            if (isCutsceneEl)
            {
                if (desired > 0 && StageDlcPackage(rdram, ctx, runtime, datPtr, desired, true))
                {
                    WriteCtxU32(ctx, kCtxA1, g_dlcMdAddr);
                    WriteCtxU32(ctx, kCtxA2, g_dlcTm3Addr);
                    g_origSetupModel(rdram, ctx, runtime);
                    EnforceActorScale(rdram, objAddr, desired, true);
                    RegisterSwappedActor(objAddr, datPtr, mdPtr, tm3Ptr, objId, desired, false, true);

                    if (g_cutsceneLogCount < 24u)
                    {
                        ++g_cutsceneLogCount;
                        std::fprintf(stderr,
                                     "[char-mod] setupModel SWAPPED (CUTSCENE el): %s (id=%d) obj=0x%08x objId=0x%04x "
                                     "dat=0x%08x md=0x%08x tm3=0x%08x scale=1.00x\n",
                                     CharacterModelName(static_cast<CharacterModel>(desired)), desired,
                                     objAddr, objId, datPtr, g_dlcMdAddr, g_dlcTm3Addr);
                        std::fflush(stderr);
                    }
                    return;
                }
                RegisterSwappedActor(objAddr, datPtr, mdPtr, tm3Ptr, objId, 0, false, true);
                g_origSetupModel(rdram, ctx, runtime);
                return;
            }

            if (isGenePlModel && ValidRdram(datPtr, 0x2000u))
            {
                uint32_t cleanGeneMd = mdPtr, cleanGeneTm3 = tm3Ptr;
                EnsureCleanGeneInPlDat(rdram, datPtr, true, cleanGeneMd, cleanGeneTm3);

                if (desired > 0 && StageDlcPackage(rdram, ctx, runtime, datPtr, desired, true))
                {
                    WriteCtxU32(ctx, kCtxA1, g_dlcMdAddr);
                    WriteCtxU32(ctx, kCtxA2, g_dlcTm3Addr);
                    g_origSetupModel(rdram, ctx, runtime);
                    EnforceActorScale(rdram, objAddr, desired, !isGameplayPl);
                    RegisterSwappedActor(objAddr, datPtr, cleanGeneMd, cleanGeneTm3, objId, desired, isGameplayPl, false);

                    if (isGameplayPl || g_cutsceneLogCount < 24u)
                    {
                        if (!isGameplayPl)
                            ++g_cutsceneLogCount;
                        std::fprintf(stderr,
                                     "[char-mod] setupModel SWAPPED (%s): %s (id=%d) obj=0x%08x objId=0x%04x "
                                     "dat=0x%08x md=0x%08x tm3=0x%08x scale=%.2fx\n",
                                     isGameplayPl ? "GAMEPLAY" : "EVENT-PL",
                                     CharacterModelName(static_cast<CharacterModel>(desired)), desired,
                                     objAddr, objId, datPtr, g_dlcMdAddr, g_dlcTm3Addr,
                                     isGameplayPl ? CharacterModelAuthenticScale(static_cast<CharacterModel>(desired)) : 1.00f);
                        std::fflush(stderr);
                    }
                    return;
                }

                // Gene (id=0) or fallback: guarantee pristine Gene pointers!
                WriteCtxU32(ctx, kCtxA1, cleanGeneMd);
                WriteCtxU32(ctx, kCtxA2, cleanGeneTm3);
                g_origSetupModel(rdram, ctx, runtime);
                EnforceActorScale(rdram, objAddr, 0, !isGameplayPl);
                RegisterSwappedActor(objAddr, datPtr, cleanGeneMd, cleanGeneTm3, objId, 0, isGameplayPl, false);
                return;
            }

            if (g_inSummonEntryEm > 0)
            {
                uint32_t hn = 0, hm = 0, ht = 0;
                uint32_t bestHeap = kAddrHeap2Struct;
                uint32_t bestMax = 0u;
                // NEVER place demon model parts in sound-only Heap 1 or subscreen Heap 3!
                const uint32_t heaps[2] = {kAddrHeap2Struct, 0x00754200u};
                for (int hi = 0; hi < 2; ++hi)
                {
                    InspectHeapFree(rdram, heaps[hi], hn, hm, ht);
                    if (hi == 0 && hm >= 0x30000u)
                    {
                        bestHeap = heaps[0];
                        bestMax = hm;
                        break;
                    }
                    if (hm > bestMax)
                    {
                        bestMax = hm;
                        bestHeap = heaps[hi];
                    }
                }
                if (ValidRdram(objAddr, 0x2d0u))
                    WriteU32(rdram, objAddr + 0x2c8u, bestHeap);

                // Visually distinct Shadow-Bound Allied Demon Palette!
                // Clones em20.dat's TM3 once per kind (0x220 Purple, 0x221 Green, 0x222 Red) into Heap 2 ONLY
                // (reclaimed cleanly on room reset — NEVER leaks into sound-only Heap 1 or subscreen Heap 3!)
                // and transforms its 16-color RGBA CLUTs so Allied Demons look unmistakably heroic/shadow-bound
                // while hostile enemy demons remain 100% vanilla!
                uint32_t useTm3 = tm3Ptr;
                if (ValidRdram(tm3Ptr, 0x40u) && std::memcmp(rdram + tm3Ptr, "TM3\0", 4) == 0 &&
                    (g_summonActiveKind >= kDemonKindPurple && g_summonActiveKind <= kDemonKindRed))
                {
                    const int kIdx = static_cast<int>(g_summonActiveKind - kDemonKindPurple); // 0=Purple, 1=Green, 2=Red
                    const uint32_t texCnt = ReadU32(rdram, tm3Ptr + 4u);
                    if (texCnt > 0u && texCnt <= 32u)
                    {
                        uint32_t maxEnd = 0x40u;
                        bool layoutOk = true;
                        for (uint32_t ti = 0; ti < texCnt; ++ti)
                        {
                            const uint32_t tOff = ReadU32(rdram, tm3Ptr + 0x10u + ti * 4u);
                            const uint32_t tAddr = tm3Ptr + tOff;
                            if (!ValidRdram(tAddr, 0x20u)) { layoutOk = false; break; }
                            const uint32_t clutSz = ReadU32(rdram, tAddr + 0x14u);
                            const uint32_t imgSz  = ReadU32(rdram, tAddr + 0x18u);
                            const uint16_t hdrSz  = ReadU16(rdram, tAddr + 0x1cu);
                            const uint32_t endOff = tOff + 0x10u + hdrSz + imgSz + clutSz;
                            if (endOff > 0x40000u || !ValidRdram(tm3Ptr, endOff)) { layoutOk = false; break; }
                            if (endOff > maxEnd) maxEnd = endOff;
                        }
                        const uint32_t alignedSz = AlignUp32(maxEnd, 64u);
                        if (layoutOk && alignedSz >= 0x1000u && alignedSz <= 0x30000u)
                        {
                            // Reuse cached recolored TM3 if still live in Heap 2 & intact!
                            if (g_allyTm3Addr[kIdx] != 0u && g_allyTm3Size[kIdx] == alignedSz &&
                                g_allyTm3Heap[kIdx] == kAddrHeap2Struct &&
                                IsBlockLiveInHeap(rdram, g_allyTm3Heap[kIdx], g_allyTm3Addr[kIdx]) &&
                                ValidRdram(g_allyTm3Addr[kIdx], alignedSz) &&
                                std::memcmp(rdram + g_allyTm3Addr[kIdx], "TM3\0", 4) == 0)
                            {
                                useTm3 = g_allyTm3Addr[kIdx];
                            }
                            else if (g_fnHeapAllocDirect)
                            {
                                // Allocate ONLY from Heap 2 (room-scoped, keeps >= 64 KB spare!).
                                // Never touch Heap 1 (CRI ADX sound/voice) or Heap 3 (Pause/Shop UI)!
                                uint32_t dstBuf = 0u, dstHeap = 0u;
                                uint32_t pn = 0, pm = 0, pt = 0;
                                InspectHeapFree(rdram, kAddrHeap2Struct, pn, pm, pt);
                                if (pm >= alignedSz + 0x10000u)
                                {
                                    const uint32_t al = CallGuestFn(g_fnHeapAllocDirect, kFnHeapAllocDirect,
                                                                    rdram, ctx, runtime, kAddrHeap2Struct, alignedSz, 64u);
                                    if (al != 0u && ValidRdram(al, alignedSz))
                                    {
                                        dstBuf = al;
                                        dstHeap = kAddrHeap2Struct;
                                    }
                                }
                                if (dstBuf != 0u)
                                {
                                    std::memcpy(rdram + dstBuf, rdram + tm3Ptr, maxEnd);
                                    // Transform every TIM3's 16/256-color RGBA CLUT into Vex's Shadow-Bound Summon theme!
                                    for (uint32_t ti = 0; ti < texCnt; ++ti)
                                    {
                                        const uint32_t tOff = ReadU32(rdram, dstBuf + 0x10u + ti * 4u);
                                        const uint32_t tAddr = dstBuf + tOff;
                                        const uint32_t clutSz = ReadU32(rdram, tAddr + 0x14u);
                                        const uint32_t imgSz  = ReadU32(rdram, tAddr + 0x18u);
                                        const uint16_t hdrSz  = ReadU16(rdram, tAddr + 0x1cu);
                                        const uint32_t clutAddr = tAddr + 0x10u + hdrSz + imgSz;
                                        const uint32_t nCol = clutSz / 4u;
                                        if (!ValidRdram(clutAddr, clutSz) || nCol == 0u || nCol > 256u)
                                            continue;
                                        for (uint32_t ci = 0; ci < nCol; ++ci)
                                        {
                                            uint8_t *px = rdram + clutAddr + ci * 4u;
                                            const float r = static_cast<float>(px[0]);
                                            const float g = static_cast<float>(px[1]);
                                            const float b = static_cast<float>(px[2]);
                                            const float luma = 0.299f * r + 0.587f * g + 0.114f * b;
                                            float nr = r, ng = g, nb = b;
                                            if (kIdx == 1)
                                            {
                                                // Allied Green Imp (0x221) -> SPECTRAL JADE-CYAN WRAITH (glowing azure-cyan + ice-gold!)
                                                if (luma > 175.0f)
                                                {
                                                    nr = std::min(255.0f, luma * 1.15f + 25.0f);
                                                    ng = std::min(255.0f, luma * 1.08f + 15.0f);
                                                    nb = std::min(255.0f, luma * 0.65f + 10.0f);
                                                }
                                                else
                                                {
                                                    nr = std::clamp(r * 0.14f + 8.0f, 0.0f, 255.0f);
                                                    ng = std::clamp(luma * 1.18f + 36.0f, 0.0f, 255.0f);
                                                    nb = std::clamp(luma * 1.48f + 78.0f, 0.0f, 255.0f);
                                                }
                                            }
                                            else if (kIdx == 0)
                                            {
                                                // Allied Purple Claw (0x220) -> ASTRAL SILVER-VIOLET PHANTOM (luminous white-silver + royal indigo!)
                                                if (luma > 155.0f)
                                                {
                                                    nr = std::min(255.0f, luma * 1.18f + 35.0f);
                                                    ng = std::min(255.0f, luma * 1.10f + 28.0f);
                                                    nb = std::min(255.0f, luma * 1.25f + 42.0f);
                                                }
                                                else
                                                {
                                                    nr = std::clamp(luma * 0.82f + 42.0f, 0.0f, 255.0f);
                                                    ng = std::clamp(luma * 0.78f + 40.0f, 0.0f, 255.0f);
                                                    nb = std::clamp(luma * 1.55f + 82.0f, 0.0f, 255.0f);
                                                }
                                            }
                                            else
                                            {
                                                // Allied Red Brute (0x222) -> HELLFIRE OBSIDIAN-GOLD OVERLORD (charred dark armor + blazing gold!)
                                                if (luma > 105.0f)
                                                {
                                                    nr = std::min(255.0f, luma * 1.42f + 52.0f);
                                                    ng = std::min(255.0f, luma * 1.05f + 24.0f);
                                                    nb = std::clamp(b * 0.22f + 8.0f, 0.0f, 255.0f);
                                                }
                                                else
                                                {
                                                    nr = std::clamp(r * 0.30f + 12.0f, 0.0f, 255.0f);
                                                    ng = std::clamp(g * 0.26f + 10.0f, 0.0f, 255.0f);
                                                    nb = std::clamp(b * 0.42f + 18.0f, 0.0f, 255.0f);
                                                }
                                            }
                                            px[0] = static_cast<uint8_t>(std::clamp(std::lround(nr), 0L, 255L));
                                            px[1] = static_cast<uint8_t>(std::clamp(std::lround(ng), 0L, 255L));
                                            px[2] = static_cast<uint8_t>(std::clamp(std::lround(nb), 0L, 255L));
                                            // Preserve px[3] PS2 GS alpha byte verbatim!
                                        }
                                    }
                                    g_allyTm3Addr[kIdx] = dstBuf;
                                    g_allyTm3Size[kIdx] = alignedSz;
                                    g_allyTm3Heap[kIdx] = dstHeap;
                                    useTm3 = dstBuf;
                                }
                            }
                        }
                    }
                }
                if (useTm3 != tm3Ptr)
                    WriteCtxU32(ctx, kCtxA2, useTm3);

                g_origSetupModel(rdram, ctx, runtime);
                const uint32_t retV0 = ReadCtxU32(ctx, kCtxV0);
                std::fprintf(stderr,
                             "[char-mod] vex-summon setupModel: obj=0x%08x id=0x%04x kind=0x%x dat=0x%08x md=0x%08x tm3=0x%08x(recolored=%d) heap=0x%08x(max=%u) -> ret=%u\n",
                             objAddr, objId, g_summonActiveKind, datPtr, mdPtr, useTm3,
                             (useTm3 != tm3Ptr) ? 1 : 0, bestHeap, bestMax, retV0);
                std::fflush(stderr);
                return;
            }

            g_origSetupModel(rdram, ctx, runtime);
        }

        // ------------------------------------------------------------------
        // Hook 2: cModel_calcParts_0x149eb8
        //   - Detects Quick Load / Slot Load in O(1) via ps2x::savestate::loadCount()
        //   - Auto-heals legacy poisoned GodlyHandMan save states when Gene (id=0) is chosen
        //   - Keeps DLC Partition + moveset + Roulette UI 100% synchronized every frame
        //   - Skips all swap logic during re-entrant calls inside cModel_setupModel!
        // ------------------------------------------------------------------
        void HookCalcParts(uint8_t *rdram, void *ctx, void *runtime)
        {
            if (g_inSetupModel > 0 || g_inHotSwap > 0)
            {
                g_origCalcParts(rdram, ctx, runtime);
                return;
            }

            // O(1) Quick Load / Slot Load detection (shared across ALL hooks so HideAllies/EmManage/Em00Move
            // can never mutate newly-loaded RDRAM with stale pre-load ally state!)
            CheckAndHandleSaveStateLoad(rdram);

            const uint32_t objAddr = ReadCtxU32(ctx, kCtxA0);
            const uint32_t playerPtr = ReadU32(rdram, kAddrPlayerPtr);
            const int desired = g_desiredModel.load(std::memory_order_acquire);

            if (objAddr != 0u && objAddr == playerPtr && ValidRdram(objAddr, 0x1600u))
            {
                // Keep core_usa.bin[0..30] R1 Roulette Wheel plaques in sync with Gene / GodlyHandMan / Vex!
                SyncCustomRouletteTextures(rdram, desired);
                const uint32_t datPtr = ReadU32(rdram, objAddr + 0x304u);
                SwappedActor *act = FindSwappedActor(objAddr);
                const int curApplied = act ? act->appliedModel : -1;
                const uint32_t curMd = ReadU32(rdram, objAddr + 0x280u);

                if (!g_loggedInitialBootState)
                {
                    g_loggedInitialBootState = true;
                    std::fprintf(stderr,
                                 "[char-mod] gameplay player active: pl=0x%08x dat=0x%08x model=%s(%d) moveset=%s protected=%d\n",
                                 objAddr, datPtr,
                                 CharacterModelName(static_cast<CharacterModel>(desired)), desired,
                                 g_movesetEnabled.load(std::memory_order_relaxed) ? "ON" : "OFF",
                                 IsProtectedDlcPartitionActive(rdram) ? 1 : 0);
                    std::fflush(stderr);
                }

                if (ValidRdram(datPtr, 0x2000u))
                {
                    // O(1) live mesh-health watchdog: catches any missing/empty/corrupt mesh list
                    // (including loading an old broken save state!) and self-heals immediately.
                    const uint32_t liveMeshHead = ReadU32(rdram, objAddr + 0x25cu);
                    const uint8_t liveMeshCnt = ReadU8(rdram, objAddr + 0x2b1u);
                    const bool liveMeshBroken = (curMd != 0u) &&
                                                (liveMeshHead == 0u || liveMeshCnt == 0u ||
                                                 !ValidRdram(liveMeshHead, 0x420u) ||
                                                 !ValidRdram(ReadU32(rdram, liveMeshHead + 0x408u), 0x20u));

                    if (desired == 0)
                    {
                        // Gene selected: ALWAYS verify BOTH live mesh (obj+0x280) AND pl00.dat[1] are pristine Gene!
                        uint32_t o0 = 0, o1 = 0, sStart = 0, sEnd = 0;
                        const bool plOk = InspectPlDatSpan(rdram, datPtr, o0, o1, sStart, sEnd);
                        const bool plPoisoned = plOk && !IsOriginalGeneScr(rdram, datPtr + o1);
                        const bool meshIsNotGene = !IsOriginalGeneScr(rdram, curMd);
                        if (curApplied != 0 || plPoisoned || meshIsNotGene || liveMeshBroken)
                        {
                            if (liveMeshBroken)
                            {
                                std::fprintf(stderr,
                                             "[char-mod] SELF-HEAL: player mesh list broken (head=0x%08x cnt=%u curMd=0x%08x) -> rebuilding Gene\n",
                                             liveMeshHead, static_cast<unsigned>(liveMeshCnt), curMd);
                                std::fflush(stderr);
                            }
                            HotSwapLiveModelMeshes(rdram, ctx, runtime, objAddr, datPtr, 0, true, false, 0u, 0u, liveMeshBroken);
                        }
                        else if (!act)
                        {
                            RegisterSwappedActor(objAddr, datPtr, curMd, ReadU32(rdram, objAddr + 0x284u),
                                                 ReadU16(rdram, objAddr + 0x2feu), 0, true, false);
                        }
                    }
                    else
                    {
                        // DLC character selected: verify DLC partition, live mesh pointer, mesh health, AND moveset binding!
                        const bool dlcLive = IsDlcPackageLiveFor(rdram, desired);
                        const bool needMeshSwap = (curApplied != desired) || !dlcLive || (curMd != g_dlcMdAddr) || liveMeshBroken;
                        const bool needMovesBind = (g_boundMovesModel != desired) || (g_boundMovesDatPtr != datPtr);
                        if (needMeshSwap || needMovesBind)
                        {
                            if (IsoModelGetAssets(static_cast<CharacterModel>(desired), false) != nullptr)
                            {
                                if (liveMeshBroken)
                                {
                                    std::fprintf(stderr,
                                                 "[char-mod] SELF-HEAL: player mesh list broken (head=0x%08x cnt=%u curMd=0x%08x) -> rebuilding %s\n",
                                                 liveMeshHead, static_cast<unsigned>(liveMeshCnt), curMd,
                                                 CharacterModelName(static_cast<CharacterModel>(desired)));
                                    std::fflush(stderr);
                                }
                                HotSwapLiveModelMeshes(rdram, ctx, runtime, objAddr, datPtr, desired, true, false, 0u, 0u, liveMeshBroken);
                            }
                        }
                    }
                }

                const SwappedActor *updated = FindSwappedActor(objAddr);
                if (updated && (updated->appliedModel == static_cast<int>(CharacterModel::GodlyHandMan) ||
                                updated->appliedModel == static_cast<int>(CharacterModel::Summoner) ||
                                updated->appliedModel == (-1)))
                {
                    // Guard GodlyHandMan/Vex/CJ single body mesh against any stray Gene mesh-hide call.
                    const uint32_t mHead = ReadU32(rdram, objAddr + 0x25cu);
                    if (ValidRdram(mHead, 0x384u))
                    {
                        const uint32_t mFlags = ReadU32(rdram, mHead + 0x380u);
                        if (mFlags & 0x1u)
                            WriteU32(rdram, mHead + 0x380u, mFlags & ~0x1u);
                    }
                }
                // Keep CJ's real vertical jump / building-edge climb height applied right before cModel_calcParts!
                if (updated && updated->appliedModel == (-1))
                {
                    const uint32_t plPosPtr = ReadU32(rdram, objAddr + 0xf0u);
                    if (ValidRdram(plPosPtr, 12u))
                    {
                        if (g_cj.climbState >= 1 && g_cj.climbState <= 4)
                        {
                            const float climbY = (g_cj.climbState == 4) ? g_cj.ledgeHeight
                                                                        : ReadF32(rdram, plPosPtr + 4u);
                            WriteF32(rdram, plPosPtr + 4u, climbY);
                            WriteF32(rdram, objAddr + 0x80u + 13u * 4u, climbY);
                        }
                        else if (g_cj.jumpState >= 1 && g_cj.jumpState <= 3 && g_cj.airOffsetY > 0.001f)
                        {
                            const float jumpY = g_cj.groundY + g_cj.airOffsetY;
                            WriteF32(rdram, plPosPtr + 4u, jumpY);
                            WriteF32(rdram, objAddr + 0x80u + 13u * 4u, jumpY);
                        }
                    }
                }
                EnforceActorScale(rdram, objAddr, updated ? updated->appliedModel : 0, false);
            }
            else if (SwappedActor *cutAct = FindSwappedActor(objAddr))
            {
                // Cutscene Gene actor: verify still valid and keep grounded 1.00x scale every frame!
                const uint32_t curDat = ReadU32(rdram, objAddr + 0x304u);
                if (curDat == cutAct->datPtr)
                {
                    const bool needCutSwap = (cutAct->appliedModel != desired) ||
                                             (desired > 0 && !IsDlcPackageLiveFor(rdram, desired));
                    if (needCutSwap && ValidRdram(curDat, 0x100u))
                    {
                        if (desired == 0 || IsoModelGetAssets(static_cast<CharacterModel>(desired), false) != nullptr)
                        {
                            HotSwapLiveModelMeshes(rdram, ctx, runtime, objAddr, curDat, desired, false,
                                                   cutAct->isCutsceneEl, cutAct->origMdPtr, cutAct->origTm3Ptr);
                        }
                    }
                    EnforceActorScale(rdram, objAddr, cutAct->appliedModel, true);
                }
            }

            g_origCalcParts(rdram, ctx, runtime);
        }

        // Unified gene addon suppression check shared by ALL 3 render paths
        // (cModel_Trans, cModel_Tag_set_scr, cModel_Trans_screen):
        //   - Never hides anything when Gene (id=0) is selected!
        //   - NEVER hides gameplay player itself (hard invariant)!
        //   - Hides gameplay pl01 coat-tails ONLY when gameplay player is actually swapped!
        //   - Hides cutscene Gene head/hair/hands/coat (el01/el02/el03/etc.) ONLY when a
        //     cutscene Gene body actor is actually swapped!
        bool ShouldSuppressGeneAddon(const uint8_t *rdram, uint32_t objAddr)
        {
            const int desired = g_desiredModel.load(std::memory_order_acquire);
            if (desired <= 0 || !rdram || !ValidRdram(objAddr, 0x310u))
                return false;

            const uint32_t playerPtr = ReadU32(rdram, kAddrPlayerPtr);
            if (objAddr == playerPtr)
                return false;

            const uint16_t objId = ReadU16(rdram, objAddr + 0x2feu);
            const uint32_t playerCoat = ValidRdram(playerPtr, 0x690u) ? ReadU32(rdram, playerPtr + 0x68cu) : 0u;
            if (IsCoatObjId(objId) || (playerCoat != 0u && objAddr == playerCoat))
            {
                const SwappedActor *plAct = FindSwappedActor(playerPtr);
                return plAct != nullptr && plAct->appliedModel > 0;
            }
            if (IsCutsceneGeneAddonObjId(objId) || IsCutsceneGeneHeadScr(rdram, ReadU32(rdram, objAddr + 0x280u)))
            {
                return HasSwappedCutsceneActor();
            }
            return false;
        }

        // ------------------------------------------------------------------
        // Hook 3: cModel_Trans_0x14a3e8 + cModel_Tag_set_scr_0x14aab8 + cModel_Trans_screen_0x14a910
        //   - Suppresses Gene's coat-tails (pl01 etc.) AND cutscene Gene's detached
        //     head/hair/hands/coat (including alpha-sorted z_00..z_11 hair strands!)
        //     across ALL 3 PS2 model render paths!
        //   - Runs GodlyHandMan's live 3-link spring-damper cape physics right before skin
        //     matrix upload in HookModelTrans.
        // ------------------------------------------------------------------
        void HookModelTrans(uint8_t *rdram, void *ctx, void *runtime)
        {
            const uint32_t objAddr = ReadCtxU32(ctx, kCtxA0);
            if (ShouldSuppressGeneAddon(rdram, objAddr))
            {
                WriteCtxPc(ctx, ReadCtxU32(ctx, kCtxRa));
                return;
            }
            const int curDesired = g_desiredModel.load(std::memory_order_acquire);
            if (curDesired > 0)
            {
                const SwappedActor *act = FindSwappedActor(objAddr);
                if (act && act->appliedModel == curDesired)
                {
                    if (GetDlcCharacterDescriptor(static_cast<CharacterModel>(curDesired)).hasDynamicCape)
                    {
                        UpdateDynamicCapePhysics(rdram, objAddr, act->appliedModel);
                        if (act->appliedModel == static_cast<int>(CharacterModel::Summoner))
                            UpdateVexHandsAndDemonArm(rdram, objAddr);
                    }
                    else if (act->appliedModel == (-1))
                    {
                        UpdateCjWeaponBones(rdram, objAddr);
                    }
                }
            }
            g_origModelTrans(rdram, ctx, runtime);
        }

        void HookTagSetScr(uint8_t *rdram, void *ctx, void *runtime)
        {
            const uint32_t objAddr = ReadCtxU32(ctx, kCtxA0);
            if (ShouldSuppressGeneAddon(rdram, objAddr))
            {
                WriteCtxPc(ctx, ReadCtxU32(ctx, kCtxRa));
                return;
            }
            g_origTagSetScr(rdram, ctx, runtime);
        }

        void HookTransScreen(uint8_t *rdram, void *ctx, void *runtime)
        {
            const uint32_t objAddr = ReadCtxU32(ctx, kCtxA0);
            if (ShouldSuppressGeneAddon(rdram, objAddr))
            {
                WriteCtxPc(ctx, ReadCtxU32(ctx, kCtxRa));
                return;
            }
            g_origTransScreen(rdram, ctx, runtime);
        }

        // ------------------------------------------------------------------
        // Hook 4: cModel_setTextureExchange_0x149ad8
        //   Skips Gene's pl00 TXE swap on non-Gene models (e.g. during God Hand
        //   Unleashed) so Demon/Stickman TM3s never index out of bounds!
        // ------------------------------------------------------------------
        void HookSetTextureExchange(uint8_t *rdram, void *ctx, void *runtime)
        {
            const int desired = g_desiredModel.load(std::memory_order_acquire);
            if (desired > 0)
            {
                const uint32_t objAddr = ReadCtxU32(ctx, kCtxA0);
                const uint32_t playerPtr = ReadU32(rdram, kAddrPlayerPtr);
                if (objAddr == playerPtr || FindSwappedActor(objAddr) != nullptr)
                {
                    WriteCtxPc(ctx, ReadCtxU32(ctx, kCtxRa));
                    return;
                }
            }
            g_origSetTexExchange(rdram, ctx, runtime);
        }

        // ------------------------------------------------------------------
        // Hook 5: cCoreSave_getComboMax_0x1fb830
        //   When Character Moveset is enabled, unlocks all 6 Square combo steps
        //   in combat (never modifying the player's actual save file!).
        // ------------------------------------------------------------------
        void HookGetComboMax(uint8_t *rdram, void *ctx, void *runtime)
        {
            const int desired = g_desiredModel.load(std::memory_order_acquire);
            const bool msOn = g_movesetEnabled.load(std::memory_order_acquire);
            // GodlyHandMan respects the player's REAL equipped Square slot count (4 by default,
            // expanding cleanly to 5-6 if upgraded). Earlier characters (1..8) stay untouched!
            if (msOn && desired > 0 && desired != static_cast<int>(CharacterModel::GodlyHandMan))
            {
                const uint32_t ra = ReadCtxU32(ctx, kCtxRa);
                const uint32_t comboId = ReadCtxU32(ctx, kCtxA1);
                // Only override when called from pl00 combat (0x100000..0x139000), never in menus/shop
                if (ra >= 0x00100000u && ra < 0x00139000u)
                {
                    const uint32_t maxSteps = (comboId == 0u) ? 6u : (comboId < 6u ? 1u : 0u);
                    WriteCtxU32(ctx, kCtxV0, maxSteps);
                    WriteCtxPc(ctx, ra);
                    return;
                }
            }
            g_origGetComboMax(rdram, ctx, runtime);
        }

        // Copies an authentic Capcom mtb3 into our double-buffered ping-pong staging slot and
        // matches ONLY the 1-byte loop flag (`origFlags` at +7) so one-shot Circle phases always
        // finish cleanly (0 softlocks!) and mashable loops repeat seamlessly, with 0 keyframe distortion!
        uint32_t StageCircleMot(uint8_t *rdram, uint32_t srcMotAddr, uint32_t srcMotSize,
                                uint32_t origMotAddr)
        {
            const uint32_t dst = g_circleStagingMotAddr[g_circleStagingFlip & 1u];
            if (dst == 0u || srcMotAddr == 0u || srcMotSize < 32u ||
                srcMotSize > kCircleStagingSize || !ValidRdram(srcMotAddr, srcMotSize) ||
                !ValidRdram(dst, srcMotSize) || !ValidRdram(origMotAddr, 8u))
                return 0u;
            if (std::memcmp(rdram + srcMotAddr, "mtb3", 4) != 0 ||
                std::memcmp(rdram + origMotAddr, "mtb3", 4) != 0)
                return 0u;

            const uint8_t origFlags = ReadU8(rdram, origMotAddr + 7u);
            std::memcpy(rdram + dst, rdram + srcMotAddr, srcMotSize);
            rdram[dst + 7u] = origFlags;
            g_circleStagingFlip ^= 1u;
            return dst;
        }

        // ------------------------------------------------------------------
        // Vex (Demon Summoner) Core Helpers: Sound, Hostile Scan, Soul Crit,
        // Async Non-Blocking em20.dat Preloader, and Allied Demon Spawner
        // ------------------------------------------------------------------
        void PlaySummonerSe(uint8_t *rdram, void *ctx, void *runtime, uint32_t seId)
        {
            if (!g_fnSndSeCallGlobal || !rdram || !ctx || !runtime)
                return;
            CallGuestFn(g_fnSndSeCallGlobal, kFnSndSeCallGlobal, rdram, ctx, runtime, 0u, seId, 0u, 0u);
        }

        // Spawns an authentic native PS2 God Hand fire / flame-ring / explosion particle burst via
        // cEsp_SpawnPos_0x306838(bank, espId, 0, posVec4Addr, -1) with f12=scale!
        // Bank 0 IDs (always resident in every stage): 0x40=Fireball Explosion, 0x4f=Flame Ignition, 0x10=Fire Ring!
        void SpawnFireVfxAt(uint8_t *rdram, void *ctx, void *runtime,
                            float x, float y, float z,
                            uint32_t bank, uint32_t espId, float scale = 1.0f)
        {
            if (g_inEspSpawn > 0 || !g_fnEspSpawnPos || !rdram || !ctx || !runtime || g_summonSetParamAddr == 0u)
                return;
            const uint32_t vecAddr = g_summonSetParamAddr + 0x100u;
            if (!ValidRdram(vecAddr, 16u))
                return;
            struct EspGuard { int &c; explicit EspGuard(int &v) : c(v) { ++c; } ~EspGuard() { --c; } } eg(g_inEspSpawn);
            WriteF32(rdram, vecAddr + 0u, x);
            WriteF32(rdram, vecAddr + 4u, y);
            WriteF32(rdram, vecAddr + 8u, z);
            WriteF32(rdram, vecAddr + 12u, 1.0f);
            CallGuestFn(g_fnEspSpawnPos, kFnEspSpawnPos, rdram, ctx, runtime,
                        bank, espId, 0u, vecAddr, 0xffffffffu, 0u, 0u,
                        0x100u, nullptr, true, scale);
        }

        bool IsEmInManageList(const uint8_t *rdram, uint32_t emAddr)
        {
            if (!rdram || emAddr == 0u || !ValidRdram(kAddrEmManage, 0x510u))
                return false;
            uint32_t node = ReadU32(rdram, kAddrEmManage + 0x500u);
            for (int guard = 0; guard < 128 && ValidRdram(node, 0x14u); ++guard)
            {
                if (ReadU32(rdram, node + 0x08u) == emAddr)
                    return true;
                node = ReadU32(rdram, node + 0x04u);
            }
            return false;
        }

        // Capcom's exact official hostile-enemy filter (verified from BOTH cEmManage_GetTargetNear_0x290a08
        // and func_00291010_0x291010 GetTargetInCone):
        //   - objId 0x0200..0x027f = hostile enemies & bosses
        //   - objId 0x0280..0x02ff = non-hostile NPCs / town citizens (cEma2 0x02a2, cEma4 0x02a4, cEma6 0x02a6, cEmad 0x02ad, etc.)
        //   - em+0x617 != 0        = Capcom's non-targetable actor flag
        bool IsHostileEnemyObjId(uint16_t oid)
        {
            return (oid >= 0x0200u && oid < 0x0280u);
        }

        bool IsHostileEnemyTarget(const uint8_t *rdram, uint32_t objAddr)
        {
            if (!rdram || objAddr == 0u || !ValidRdram(objAddr, 0x620u))
                return false;
            const uint16_t oid = ReadU16(rdram, objAddr + 0x2feu);
            if (!IsHostileEnemyObjId(oid))
                return false;
            if (ReadU8(rdram, objAddr + 0x617u) != 0u)
                return false;
            return true;
        }

        bool HasHostileEnemyNear(const uint8_t *rdram, uint32_t plAddr, float maxDist)
        {
            if (!rdram || !ValidRdram(plAddr, 0x110u) || !ValidRdram(kAddrEmManage, 0x510u))
                return false;
            const uint32_t plPosPtr = ReadU32(rdram, plAddr + 0xf0u);
            if (!ValidRdram(plPosPtr, 12u))
                return false;
            const float px = ReadF32(rdram, plPosPtr + 0u);
            const float py = ReadF32(rdram, plPosPtr + 4u);
            const float pz = ReadF32(rdram, plPosPtr + 8u);
            const float maxSq = maxDist * maxDist;

            uint32_t node = ReadU32(rdram, kAddrEmManage + 0x500u);
            for (int guard = 0; guard < 128 && ValidRdram(node, 0x14u); ++guard)
            {
                const uint32_t em = ReadU32(rdram, node + 0x08u);
                node = ReadU32(rdram, node + 0x04u);
                if (em == 0u || IsAllyDemon(em) || !ValidRdram(em, 0x620u))
                    continue;
                const uint32_t flags = ReadU32(rdram, em + 0x250u);
                if (flags & 0x80000000u)
                    continue;
                const int16_t hp = ReadI16(rdram, em + 0x54au);
                if (hp <= 0)
                    continue;
                if (!IsHostileEnemyTarget(rdram, em))
                    continue;
                const uint32_t ep = ReadU32(rdram, em + 0xf0u);
                if (!ValidRdram(ep, 12u))
                    continue;
                const float dx = ReadF32(rdram, ep + 0u) - px;
                const float dy = ReadF32(rdram, ep + 4u) - py;
                const float dz = ReadF32(rdram, ep + 8u) - pz;
                if (dx * dx + dy * dy + dz * dz <= maxSq)
                    return true;
            }
            return false;
        }

        // Soul Crit & Phantom Counter Synergy (Vex only):
        //   - After a close Shadow-Phase Dodge (Phantom Counter armed), Vex's next strike lands
        //     a 1.65x SOUL CRIT, shaves 2.0s off summon cooldown, builds God Hand hype, and triggers
        //     a dramatic cloak billow + crisp audio crunch!
        //   - Heavy finishers while Allied Demons are fighting alongside Vex earn a 1.35x Pact Crit!
        uint32_t ApplyVexSoulCrit(uint8_t *rdram, void *ctx, void *runtime,
                                  uint32_t basePwr, bool isHeavyFinisher)
        {
            const int64_t now = NowMonoMs();
            const bool phantomArmed = (now < g_phantomCounterUntilMs);
            const bool pactSynergy = (!phantomArmed && isHeavyFinisher && g_allyDemonCount > 0);
            if (!phantomArmed && !pactSynergy)
                return basePwr;

            const float mul = phantomArmed ? 1.65f : 1.35f;
            const uint32_t critPwr = std::max<uint32_t>(basePwr + 4u, static_cast<uint32_t>(std::lround(basePwr * mul)));
            if (phantomArmed)
            {
                g_phantomCounterUntilMs = 0;
                if (g_summonCooldownUntilMs > now)
                    g_summonCooldownUntilMs = std::max(now, g_summonCooldownUntilMs - 2000);
                if (g_fnAddGameLevelPt && ctx && runtime)
                    CallGuestFn(g_fnAddGameLevelPt, kFnAddGameLevelPt, rdram, ctx, runtime, kAddrCoreSave, 20u);
                TriggerCapeSurge(0.46f);
                PlaySummonerSe(rdram, ctx, runtime, 0x0016u);
            }
            else
            {
                TriggerCapeSurge(0.32f);
            }
            g_recentCritFlashUntilMs = now + 900;
            g_vexFireHitUntilMs = std::max(g_vexFireHitUntilMs, now + 650);
            if (g_demonArmDurMs == 0 || (now - g_demonArmStartMs) > g_demonArmDurMs)
                TriggerDemonArmTransform(0, 480);
            UpdateSummonHudStatus();
            return critPwr;
        }

        uint32_t FindEmManageNodeFor(const uint8_t *rdram, uint32_t emAddr)
        {
            if (!rdram || emAddr == 0u || !ValidRdram(kAddrEmManage, 0x510u))
                return 0u;
            uint32_t node = ReadU32(rdram, kAddrEmManage + 0x500u);
            for (int guard = 0; guard < 128 && ValidRdram(node, 0x14u); ++guard)
            {
                if (ReadU32(rdram, node + 0x08u) == emAddr)
                    return node;
                node = ReadU32(rdram, node + 0x04u);
            }
            return 0u;
        }

        void SyncAllyStateToRdram(uint8_t *rdram)
        {
            if (!rdram || !ValidRdram(kAllySaveRdramAddr, 0x40u))
                return;
            const int64_t now = NowMonoMs();
            WriteU32(rdram, kAllySaveRdramAddr + 0x00u, kAllySaveMagic);
            WriteU32(rdram, kAllySaveRdramAddr + 0x04u, static_cast<uint32_t>(std::clamp(g_allyDemonCount, 0, kMaxAllyDemons)));
            for (int i = 0; i < kMaxAllyDemons; ++i)
            {
                const uint32_t off = kAllySaveRdramAddr + 0x08u + static_cast<uint32_t>(i) * 12u;
                const uint32_t nodeOff = kAllySaveRdramAddr + 0x20u + static_cast<uint32_t>(i) * 4u;
                if (i < g_allyDemonCount)
                {
                    const int64_t rem = std::clamp<int64_t>(g_allyDemons[i].expireMs - now, 1000, kAllyLifetimeMs);
                    WriteU32(rdram, off + 0u, g_allyDemons[i].objAddr);
                    WriteU32(rdram, off + 4u, g_allyDemons[i].kind);
                    WriteU32(rdram, off + 8u, static_cast<uint32_t>(rem));
                    WriteU32(rdram, nodeOff, FindEmManageNodeFor(rdram, g_allyDemons[i].objAddr));
                }
                else
                {
                    WriteU32(rdram, off + 0u, 0u);
                    WriteU32(rdram, off + 4u, 0u);
                    WriteU32(rdram, off + 8u, 0u);
                    WriteU32(rdram, nodeOff, 0u);
                }
            }
        }

        void RestoreAllyStateFromRdram(uint8_t *rdram)
        {
            g_needRestoreAlliesAfterLoad = false;
            g_allyListHide = AllyEmListHideState{};
            if (!rdram || !ValidRdram(kAllySaveRdramAddr, 0x40u))
                return;
            if (ReadU32(rdram, kAllySaveRdramAddr + 0x00u) != kAllySaveMagic)
                return;
            const uint32_t savedCnt = std::min<uint32_t>(ReadU32(rdram, kAllySaveRdramAddr + 0x04u), kMaxAllyDemons);
            const int64_t now = NowMonoMs();
            g_allyDemonCount = 0;
            for (uint32_t i = 0; i < savedCnt; ++i)
            {
                const uint32_t off = kAllySaveRdramAddr + 0x08u + i * 12u;
                const uint32_t nodeOff = kAllySaveRdramAddr + 0x20u + i * 4u;
                const uint32_t em = ReadU32(rdram, off + 0u);
                const uint32_t kind = ReadU32(rdram, off + 4u);
                const uint32_t rem = std::clamp<uint32_t>(ReadU32(rdram, off + 8u), 5000u, static_cast<uint32_t>(kAllyLifetimeMs));
                const uint32_t savedNode = ReadU32(rdram, nodeOff);
                const bool objLive = (em != 0u && ValidRdram(em, 0x570u) &&
                                      ReadU16(rdram, em + 0x2feu) == kDemonObjIdEm20 &&
                                      ((ReadU32(rdram, em + 0x250u) & 0x80000000u) == 0u) &&
                                      ReadI16(rdram, em + 0x54au) > 0);
                bool inList = objLive && IsEmInManageList(rdram, em);
                // Self-heal any cEmManage node that was hidden (node+0x08 == 0) when a Quick Save was taken!
                if (objLive && !inList && ValidRdram(kAddrEmManage, 0x510u))
                {
                    uint32_t healNode = 0u;
                    if (savedNode >= kAddrEmManage && savedNode < kAddrEmManage + 64u * 0x14u &&
                        ((savedNode - kAddrEmManage) % 0x14u) == 0u &&
                        ReadU8(rdram, savedNode + 0x10u) != 0u && ReadU32(rdram, savedNode + 0x08u) == 0u)
                    {
                        healNode = savedNode;
                    }
                    else
                    {
                        uint32_t cur = ReadU32(rdram, kAddrEmManage + 0x500u);
                        for (int guard = 0; guard < 128 && ValidRdram(cur, 0x14u); ++guard)
                        {
                            if (ReadU8(rdram, cur + 0x10u) != 0u && ReadU32(rdram, cur + 0x08u) == 0u)
                            {
                                healNode = cur;
                                break;
                            }
                            cur = ReadU32(rdram, cur + 0x04u);
                        }
                    }
                    if (healNode != 0u)
                    {
                        WriteU32(rdram, healNode + 0x08u, em);
                        WriteU32(rdram, kAddrEmManage + 0x508u, ReadU32(rdram, kAddrEmManage + 0x508u) + 1u);
                        inList = true;
                        std::fprintf(stderr,
                                     "[char-mod] vex-summon: self-healed hidden cEmManage node 0x%08x for restored ally 0x%08x!\n",
                                     healNode, em);
                        std::fflush(stderr);
                    }
                }
                if (objLive && inList)
                {
                    AllyDemon &ad = g_allyDemons[g_allyDemonCount++];
                    ad = AllyDemon{};
                    ad.objAddr = em;
                    ad.kind = kind;
                    ad.spawnMs = now;
                    ad.expireMs = now + static_cast<int64_t>(rem);
                    ad.hpBoosted = true;
                    if (ValidRdram(em, 0x620u))
                        rdram[em + 0x616u] = 1u; // Keep overhead red HP bar hidden!
                }
                else if (em != 0u)
                {
                    const uint16_t oid = ValidRdram(em, 0x300u) ? ReadU16(rdram, em + 0x2feu) : 0u;
                    const uint32_t fl = ValidRdram(em, 0x254u) ? ReadU32(rdram, em + 0x250u) : 0u;
                    const int16_t hp = ValidRdram(em, 0x54cu) ? ReadI16(rdram, em + 0x54au) : 0;
                    std::fprintf(stderr,
                                 "[char-mod] vex-summon: save-state ally 0x%08x not restored (inList=%d oid=0x%04x fl=0x%x hp=%d)\n",
                                 em, inList ? 1 : 0, static_cast<unsigned>(oid), fl, static_cast<int>(hp));
                    std::fflush(stderr);
                }
            }
            SyncAllyStateToRdram(rdram);
            UpdateSummonHudStatus();
            if (g_allyDemonCount > 0)
            {
                std::fprintf(stderr, "[char-mod] vex-summon: restored %d allied demon(s) cleanly from save-state!\n", g_allyDemonCount);
                std::fflush(stderr);
            }
        }

        // O(1) centralized save-state load handler — MUST run at entry of every hook touching ally/list/DLC state
        // so HideAlliesFromEmList/HookEmManageMain/HookEm00Move can NEVER corrupt newly loaded RDRAM with stale
        // pre-load g_allyDemonCount or g_allyListHide!
        bool CheckAndHandleSaveStateLoad(uint8_t *rdram)
        {
            if (!rdram)
                return false;
            auto fnLc = g_fnSaveStateLoadCount.load(std::memory_order_relaxed);
            if (!fnLc)
                return false;
            const uint64_t lc = fnLc();
            if (lc == g_lastObservedSaveLoads)
                return false;

            g_lastObservedSaveLoads = lc;
            g_swappedActorCount = 0;
            g_capeStates.clear();
            g_allyListHide = AllyEmListHideState{};
            ResetSummonerTransientState(true);
            ResetCjTransientState();
            g_cj.needRestoreAfterLoad = true;
            g_dyingAllyAddrs.fill(0u);
            g_needRestoreAlliesAfterLoad = true;
            g_needSanitizeBgmAfterLoad = true;
            g_needSanitizeHeapsAfterLoad = true;
            g_dlcArenaBase = 0u;
            g_dlcArenaCap = 0u;
            g_dlcUsingProtected = false;
            g_dlcStagedModel = -1;
            g_fallbackBlocks.clear();
            PruneDeadSpilledRecords(rdram, g_heap2SpilledBlocks);
            PruneDeadSpilledRecords(rdram, g_heap3SpilledBlocks);
            // Re-adopt any live blocks sitting in Heap 3 (0x00754230) in the loaded savestate:
            // g_heap2SpilledBlocks lives in native RAM (not PS2 RDRAM), so after a Quick Load in a
            // fresh session it starts empty even though Heap-2-spilled enemies/models are still live
            // inside Heap 3 [0x01110000..0x011c0000). Without adopting them here, closing the Pause
            // Menu calls cHeap_reset(Heap 3), wipes those live enemies, and the next Pause Menu
            // allocates textures straight over enemy vtables (0x30f854 ObjTrans crash)!
            if (ValidRdram(0x00754230u, 16u))
            {
                const uint32_t h3Head = ReadU32(rdram, 0x00754230u);
                if (ValidRdram(h3Head, 0x20u))
                {
                    uint32_t adopted = 0u;
                    uint32_t node = ReadU32(rdram, h3Head + 0x08u);
                    for (uint32_t i = 0; i < 4096u && ValidRdram(node, 0x20u); ++i)
                    {
                        const uint32_t owner = ReadU32(rdram, node);
                        const uint32_t next = ReadU32(rdram, node + 0x08u);
                        const uint32_t bsz = ReadU32(rdram, node + 0x10u);
                        const uint32_t userPtr = node + 0x20u;
                        if (owner == 0x00754230u && bsz >= 0x20u &&
                            !IsSpilledRecord(g_heap2SpilledBlocks, userPtr))
                        {
                            g_heap2SpilledBlocks.push_back(SpilledHeapBlock{userPtr, 0x00754230u, bsz - 0x20u});
                            ++adopted;
                        }
                        if (next == 0u || next == node)
                            break;
                        node = next;
                    }
                    if (adopted > 0u)
                    {
                        std::fprintf(stderr,
                                     "[char-mod] heap-spill: re-adopted %u live Heap 3 spilled block(s) from save-state\n",
                                     adopted);
                        std::fflush(stderr);
                    }
                }
            }
            if (g_em20BufAddr != 0u && !IsBlockLiveInHeap(rdram, g_em20OwnerHeap, g_em20BufAddr))
            {
                g_em20BufAddr = 0u;
                g_em20OwnerHeap = 0u;
            }
            for (int ti = 0; ti < 3; ++ti)
            {
                if (g_allyTm3Addr[ti] != 0u && !IsBlockLiveInHeap(rdram, g_allyTm3Heap[ti], g_allyTm3Addr[ti]))
                {
                    g_allyTm3Addr[ti] = 0u;
                    g_allyTm3Size[ti] = 0u;
                    g_allyTm3Heap[ti] = 0u;
                }
            }
            g_stageErrLogCount = 0u;
            ClearBoundMoves();
            g_customRouletteMsgAddr.fill(0u);
            g_customRouletteMsgModel = 0;
            g_rouletteTextBase = 0u;
            g_allyProxyAddr = 0u;
            g_summonSetParamAddr = 0u;
            g_pl00MotAddrToSlot.clear();
            g_pl00MotIndexDatPtr = 0u;
            std::fprintf(stderr,
                         "[char-mod] save-state load #%llu detected -> refreshing DLC state (protected=%d)\n",
                         static_cast<unsigned long long>(lc),
                         IsProtectedDlcPartitionActive(rdram) ? 1 : 0);
            std::fflush(stderr);
            // Immediately enforce exact cHeap free-gap invariants on Quick Load so corrupted savestates
            // (e.g. legacy Heap 3 gap inflation) can never overflow into Heap 2 even before EmManage ticks!
            SanitizeAndRepairHeap(rdram, 0x00754210u, "save-load");
            SanitizeAndRepairHeap(rdram, kAddrHeap2Struct, "save-load");
            SanitizeAndRepairHeap(rdram, 0x00754230u, "save-load");

            // Immediately restore active Allied Demons BEFORE any hook on this frame runs HideAllies/Em00Move!
            const int desired = g_desiredModel.load(std::memory_order_acquire);
            const uint32_t plAddr = ReadU32(rdram, kAddrPlayerPtr);
            const bool inCutscene = (ReadU32(rdram, 0x00747a84u) & 0x20000000u) != 0u;
            const bool gameplayActive = !inCutscene && ValidRdram(plAddr, 0x1680u) &&
                                        ((ReadU32(rdram, 0x00747a78u) & 0x40000000u) == 0u);
            if (desired == static_cast<int>(CharacterModel::Summoner) && gameplayActive)
                RestoreAllyStateFromRdram(rdram);
            return true;
        }

        // Exact per-catchType victim cPl 2f5, snap offset, yawOff, & paired func_0023a300(grabberEm, motIdx) table
        // extracted directly from SLUS_215.03 cPl::SetCatchedByEnemy_0x129718 (0x00129718) & 2f4=1 table (0x003bd328)!
        // CRITICAL: In SLUS_215.03, ct=9..11 map to cPl 2f5=26..28, shifting ct=12..20 down by 3 to 2f5=17..25!
        //   (e.g. ct=16 [em0a robot-woman slap, f5=88] is 2f5=21 -> mot=28 em0a[1308], NOT 2f5=24!)
        struct CatchPairInfo
        {
            uint8_t plCatchF5;
            float lx;
            float lz;
            uint8_t mode;
            float yawOff;
            int16_t startMot;
            int16_t loopMot;
            int16_t finishMot;
            int16_t escapeMot;
            bool usesPl00Flinch;
        };

        CatchPairInfo LookupCatchPairInfo(uint32_t catchType)
        {
            constexpr float kPi = 3.14159265f;
            static constexpr CatchPairInfo kTable[28] = {
                { 8u, -0.167f,  1.018f, 0u, 0.0f,  0, -1,  1,  2, false}, // ct=0  -> 2f5=8  (thug front hold -> slam -> break free)
                { 9u, -0.044f,  1.227f, 0u, 0.0f,  3, -1,  4,  5, false}, // ct=1  -> 2f5=9  (thug hold/beatdown)
                {10u, -0.507f,  0.140f, 0u, 0.0f,  6, -1, -1, -1, false}, // ct=2  -> 2f5=10 (side grab/throw)
                {11u, -0.075f,  0.637f, 0u, 0.0f,  7,  8,  9, 10, false}, // ct=3  -> 2f5=11 (close knee/grapple: 7->8 loop->9 fin/10 esc)
                {12u, -0.082f,  0.001f, 0u, 0.0f, 11, 12, 13, 14, false}, // ct=4  -> 2f5=12 (bearhug/back clinch: 11->12 loop->13 fin/14 esc)
                {13u,  0.046f,  0.625f, 0u,  kPi, 15, -1, -1, -1, false}, // ct=5  -> 2f5=13 (back-facing grab: yawOff=PI!)
                {14u, -0.417f,  1.122f, 0u, 0.0f, 16, -1, -1, -1, false}, // ct=6  -> 2f5=14
                {15u, -0.605f, -0.073f, 0u, 0.0f, 17, -1, 18, -1, false}, // ct=7  -> 2f5=15
                {16u, -0.115f,  1.013f, 0u, 0.0f, 19, -1, 20, -1, false}, // ct=8  -> 2f5=16
                {26u,  0.063f,  1.121f, 0u,  kPi, 33, -1, -1, -1, false}, // ct=9  -> 2f5=26 (back-facing: yawOff=PI!)
                {27u,  0.027f,  1.369f, 0u, 0.0f, 34, -1, -1, -1, false}, // ct=10 -> 2f5=27 (Shannon grab)
                {28u, -0.070f,  1.007f, 0u, 0.0f, 40, 41, 43, 42, false}, // ct=11 -> 2f5=28 (40->41 loop->43 fin/42 esc)
                {17u,  0.147f,  1.406f, 0u, 0.0f, 21, -1, 22, -1, false}, // ct=12 -> 2f5=17
                {18u,  0.000f,  0.900f, 0u, 0.0f, 23, -1, 24, -1, false}, // ct=13 -> 2f5=18
                {19u,  0.000f,  0.900f, 0u, 0.0f, 25, -1, 26, -1, false}, // ct=14 -> 2f5=19
                {20u, -0.071f,  3.943f, 0u, 0.0f, 27, -1, -1, -1, false}, // ct=15 -> 2f5=20 (whip/long-range grab)
                {21u,  0.097f,  0.600f, 0u, 0.0f, 28, -1, -1, -1, false}, // ct=16 -> 2f5=21 (robot-woman slap! mot=28 em0a[1308]; mot=29 is lethal-KO-only!)
                {22u,  0.039f,  0.098f, 0u, 0.0f, 30, -1, -1, 31, false}, // ct=17 -> 2f5=22 (robot-woman hold! mot=30 em0a[1323]; mot=31 is 2f6=2 break-free!)
                {23u,  0.000f,  0.000f, 0u,  kPi, 32, -1, -1, -1, false}, // ct=18 -> 2f5=23 (back-facing: yawOff=PI!)
                {24u, -0.100f,  1.000f, 0u, 0.0f, -1, -1, 39, -1, true }, // ct=19 -> 2f5=24 (func_0011FD10 ground punch-flurry: pl00 79/310/312!)
                {25u, -0.135f,  0.762f, 0u, 0.0f, 35, -1, -1, 36, false}, // ct=20 -> 2f5=25 (mot=35; mot=37 is lethal-KO-only; mot=36 escape!)
                {29u, -0.238f,  1.540f, 0u, 0.0f, 44, -1, -1, -1, false}, // ct=21 -> 2f5=29
                {30u, -0.257f,  1.641f, 0u, 0.0f, 45, -1, -1, -1, false}, // ct=22 -> 2f5=30
                {31u, -0.128f,  0.870f, 0u, 0.0f, 46, -1, 47, -1, false}, // ct=23 -> 2f5=31
                {32u,  0.124f,  0.871f, 0u, 0.0f, 48, -1, 49, -1, false}, // ct=24 -> 2f5=32
                {33u, -0.416f, -0.426f, 0u,  kPi, 50, -1, -1, -1, false}, // ct=25 -> 2f5=33 (back-facing: yawOff=PI!)
                {34u,  0.017f,  0.542f, 0u, 0.0f, 51, -1, -1, -1, false}, // ct=26 -> 2f5=34 (overhead lift/slam: em0a[1314]!)
                {35u, -0.284f,  0.587f, 0u, 0.0f, 52, 53, -1, 55, false}, // ct=27 -> 2f5=35 (52->53 loop; 54 lethal-KO-only; 55 esc!)
            };
            if (catchType < 28u)
                return kTable[catchType];
            if (catchType == 40u)
                return CatchPairInfo{36u, 0.517f, 0.530f, 0u, 0.0f, -1, -1, -1, -1, true}; // Verified from 2f5=36 func_001228D8
            if (catchType == 41u)
                return CatchPairInfo{37u, 0.000f, 0.900f, 0u, 0.0f, 86, -1, 87, -1, false}; // Verified from 2f5=37 func_00122A50
            return CatchPairInfo{24u, 0.000f, 0.900f, 0u, 0.0f, -1, -1, -1, -1, true};
        }

        void SetObjCollisionSolidActive(uint8_t *rdram, void *ctx, void *runtime, uint32_t objAddr, bool active)
        {
            if (!rdram || !ctx || !runtime || !g_fnCollisionSolidSetActive || objAddr == 0u)
                return;
            CallGuestFn(g_fnCollisionSolidSetActive, kFnCollisionSolidSetActive,
                        rdram, ctx, runtime, kAddrCollisionSolidManage, objAddr, active ? 1u : 0u);
        }

        // Syncs cModel prevPos (+0x490..+0x498) and cached pos (+0xb0..+0xb8) to current *(obj+0xf0),
        // matching cPl::Move (0x00108948..0x0010895c) so IK_InverseKinematics never sees a teleport jump!
        void SyncAllyPrevPos(uint8_t *rdram, uint32_t allyEm)
        {
            if (!rdram || !ValidRdram(allyEm, 0x4a0u))
                return;
            const uint32_t ap = ReadU32(rdram, allyEm + 0xf0u);
            if (!ValidRdram(ap, 12u))
                return;
            const float x = ReadF32(rdram, ap + 0u);
            const float y = ReadF32(rdram, ap + 4u);
            const float z = ReadF32(rdram, ap + 8u);
            WriteF32(rdram, allyEm + 0xb0u, x);
            WriteF32(rdram, allyEm + 0xb4u, y);
            WriteF32(rdram, allyEm + 0xb8u, z);
            WriteF32(rdram, allyEm + 0x490u, x);
            WriteF32(rdram, allyEm + 0x494u, y);
            WriteF32(rdram, allyEm + 0x498u, z);
        }

        // Executes Capcom's EXACT 3-step skeleton pipeline verified from cEm00::Move (0x00209aac..0x00209ac0)
        // and cPl::Move (0x00108904..0x0010891c):
        //   1) cModel_calcParts(obj)                  [0x00149eb8]
        //   2) IK_InverseKinematics(obj + 0x448, obj) [0x00152a20] — CRITICAL! Solves 2-bone Leg IK (b18..b24)!
        //   3) cModel_calcWorldParts(obj)             [0x0014a038]
        void RebuildAllySkeletonWithIK(uint8_t *rdram, void *ctx, void *runtime, uint32_t allyEm)
        {
            if (!rdram || !ctx || !runtime || !ValidRdram(allyEm, 0x4a0u))
                return;
            if (g_origCalcParts)
                CallGuestFn(g_origCalcParts, kFnCalcParts, rdram, ctx, runtime, allyEm);
            if (g_fnIkSolve)
                CallGuestFn(g_fnIkSolve, kFnIkSolve, rdram, ctx, runtime, allyEm + 0x448u, allyEm);
            if (g_fnCalcMatrix)
                CallGuestFn(g_fnCalcMatrix, kFnCalcMatrix, rdram, ctx, runtime, allyEm);
            SyncAllyPrevPos(rdram, allyEm);
        }

        // Calls Capcom's exact cPl::SnapToGrabber (0x001299f0) directly on an Allied Demon!
        // Verified from SLUS_215.03 (0x1299f0..0x129b78): aligns victim & grabber face-to-face (plus f12=yawOff),
        // snaps XZ to (localX * grabberScaleX, localZ * grabberScaleZ), and zeroes both velocities.
        bool SnapAllyToGrabberNative(uint8_t *rdram, void *ctx, void *runtime,
                                     uint32_t allyEm, uint32_t grabberEm,
                                     float localX, float localZ, uint8_t facingMode,
                                     float yawOffset = 0.0f)
        {
            if (!rdram || !ctx || !runtime || !g_fnSnapToGrabber || g_summonSetParamAddr == 0u ||
                !ValidRdram(allyEm, 0x560u) || !ValidRdram(grabberEm, 0x560u))
                return false;
            const uint32_t vecAddr = g_summonSetParamAddr + 0x180u;
            if (!ValidRdram(vecAddr, 16u))
                return false;
            // Align Y height with grabber ground before snapping XZ
            const uint32_t ap = ReadU32(rdram, allyEm + 0xf0u);
            const uint32_t gp = ReadU32(rdram, grabberEm + 0xf0u);
            if (ValidRdram(ap, 12u) && ValidRdram(gp, 12u))
                WriteF32(rdram, ap + 4u, ReadF32(rdram, gp + 4u));
            WriteF32(rdram, vecAddr + 0u, localX);
            WriteF32(rdram, vecAddr + 4u, 0.0f);
            WriteF32(rdram, vecAddr + 8u, localZ);
            WriteF32(rdram, vecAddr + 12u, 1.0f);
            CallGuestFn(g_fnSnapToGrabber, kFnSnapToGrabber, rdram, ctx, runtime,
                        allyEm, grabberEm, vecAddr, static_cast<uint32_t>(facingMode),
                        0u, 0u, 0u, 0x100u, nullptr, true, yawOffset);
            SyncAllyPrevPos(rdram, allyEm);
            return true;
        }

        // Pins a ground-held Allied Demon cleanly to grabberEm's CURRENT XZ & yaw at fixed groundY WITHOUT
        // mutating grabberEm->rotY or sinking into the floor if the grabber applies a scaleY height offset!
        void PinAllyToGrabberExact(uint8_t *rdram, uint32_t allyEm, uint32_t grabberEm,
                                   float localX, float localZ, float yawOffset, float groundY)
        {
            if (!rdram || !ValidRdram(allyEm, 0x560u) || !ValidRdram(grabberEm, 0x560u))
                return;
            const uint32_t ap = ReadU32(rdram, allyEm + 0xf0u);
            const uint32_t gp = ReadU32(rdram, grabberEm + 0xf0u);
            if (!ValidRdram(ap, 12u) || !ValidRdram(gp, 12u))
                return;
            const float gx = ReadF32(rdram, gp + 0u);
            const float gz = ReadF32(rdram, gp + 8u);
            const float gYaw = ReadF32(rdram, grabberEm + 0x104u);
            const float rawSx = ReadF32(rdram, grabberEm + 0x110u);
            const float rawSz = ReadF32(rdram, grabberEm + 0x118u);
            const float gSx = (std::isfinite(rawSx) && rawSx > 0.25f && rawSx < 3.0f) ? rawSx : 1.0f;
            const float gSz = (std::isfinite(rawSz) && rawSz > 0.25f && rawSz < 3.0f) ? rawSz : 1.0f;
            const float lx = localX * gSx;
            const float lz = localZ * gSz;
            const float s = std::sin(gYaw);
            const float c = std::cos(gYaw);
            WriteF32(rdram, ap + 0u, gx + lx * c + lz * s);
            WriteF32(rdram, ap + 4u, groundY);
            WriteF32(rdram, ap + 8u, gz - lx * s + lz * c);
            float aYaw = gYaw + 3.14159265f + yawOffset;
            while (aYaw > 3.14159265f) aYaw -= 6.2831853f;
            while (aYaw < -3.14159265f) aYaw += 6.2831853f;
            WriteF32(rdram, allyEm + 0x100u, 0.0f);
            WriteF32(rdram, allyEm + 0x104u, aYaw);
            WriteF32(rdram, allyEm + 0x108u, 0.0f);
            WriteF32(rdram, allyEm + 0x550u, 0.0f);
            WriteF32(rdram, allyEm + 0x554u, 0.0f);
            WriteF32(rdram, allyEm + 0x558u, 0.0f);
            SyncAllyPrevPos(rdram, allyEm);
        }

        // Plays Capcom's exact ct=16 standing ground flinch/recoil animation directly from resident pl00.dat
        // (slots 79/80, 310/311, 312/313 verified from func_0011FD10 @ 0x11fe28..0x11fe64; b0_Y=[0.97..1.12]
        // — 100% grounded, 1:1 compatible with em20 bones 0..28!).
        bool PlayPl00GroundFlinchOnAlly(uint8_t *rdram, void *ctx, void *runtime,
                                        uint32_t allyEm, uint8_t step)
        {
            if (!rdram || !ctx || !runtime || !g_origPlayMotion || !ValidRdram(allyEm, 0x560u))
                return false;
            const uint32_t realPl = ReadU32(rdram, kAddrPlayerPtr);
            if (!ValidRdram(realPl, 0x310u))
                return false;
            const uint32_t plDat = ReadU32(rdram, realPl + 0x304u);
            if (!ValidRdram(plDat, 0x600u))
                return false;
            const uint32_t slotCnt = ReadU32(rdram, plDat);
            static constexpr uint32_t kFlinchPairs[3][2] = {{79u, 80u}, {310u, 311u}, {312u, 313u}};
            const uint32_t motSlot = kFlinchPairs[step % 3u][0];
            const uint32_t seqSlot = kFlinchPairs[step % 3u][1];
            if (seqSlot >= slotCnt)
                return false;
            const uint32_t motOff = ReadU32(rdram, plDat + 4u + motSlot * 4u);
            const uint32_t seqOff = ReadU32(rdram, plDat + 4u + seqSlot * 4u);
            if (motOff == 0u || seqOff == 0u)
                return false;
            const uint32_t motPtr = plDat + motOff;
            const uint32_t seqPtr = plDat + seqOff;
            if (!ValidRdram(motPtr, 32u) || std::memcmp(rdram + motPtr, "mtb3", 4) != 0 ||
                !ValidRdram(seqPtr, 16u))
                return false;
            CallGuestFn(g_origPlayMotion, kFnPlayMotion, rdram, ctx, runtime,
                        allyEm, motPtr, seqPtr, 0u, 0u, 0u, 0u, 0x100u, nullptr, true, 0.0f);
            return true;
        }

        // Plays grabberEm's EXACT paired "being held/beaten/thrown" mtb3+SEQ animation (0x0023a300)
        // directly onto the caught Allied Demon (0..28 humanoid bones match pl00 1:1!).
        // CRITICAL: Explicitly zeroes BOTH f12 (blendFrames=0) AND f13 (startFrame=0) so cEm00_GetPlMotion
        // NEVER inherits stale garbage in $f13 as the animation's start frame!
        bool PlayPairedCatchMot(uint8_t *rdram, void *ctx, void *runtime,
                                uint32_t grabberEm, uint32_t allyEm, int16_t motIdx)
        {
            if (!rdram || !ctx || !runtime || !g_fnEmPlayPairMot || motIdx < 0 || motIdx >= 88 ||
                !ValidRdram(grabberEm, 0x560u) || !ValidRdram(allyEm, 0x560u))
                return false;
            const uint32_t prevOverride = g_getplayerOverrideObj;
            const uint32_t prevSuppress = g_allyHeldSuppressPlayMotion;
            g_getplayerOverrideObj = allyEm;
            g_allyHeldSuppressPlayMotion = 0u;
            g_pairedMotPlayedOk = false;
            CallGuestFn(g_fnEmPlayPairMot, kFnEmPlayPairMot, rdram, ctx, runtime,
                        grabberEm, static_cast<uint32_t>(motIdx), 0u, 0u, 0u, 0u, 0u,
                        0x100u, nullptr, true, 0.0f, true, 0.0f);
            const bool ok = g_pairedMotPlayedOk;
            g_allyHeldSuppressPlayMotion = prevSuppress;
            g_getplayerOverrideObj = prevOverride;
            return ok;
        }

        // Cleanly exits a caught Allied Demon back into normal combat on the ground!
        void FinishAllyGrabCleanly(uint8_t *rdram, AllyDemon &ad, int64_t nowMs, bool snapToGroundY,
                                   void *ctx = nullptr, void *runtime = nullptr)
        {
            const uint32_t al = ad.objAddr;
            const uint32_t prevGrabber = ad.grabbedByEm;
            if (rdram && al != 0u && ValidRdram(al, 0x5c0u))
            {
                const uint32_t ap = ReadU32(rdram, al + 0xf0u);
                if (snapToGroundY && ValidRdram(ap, 12u))
                {
                    WriteF32(rdram, ap + 4u, ad.grabGroundY);
                    WriteF32(rdram, al + 0xb4u, ad.grabGroundY);
                }
                SyncAllyPrevPos(rdram, al);
                WriteF32(rdram, al + 0x550u, 0.0f);
                WriteF32(rdram, al + 0x554u, 0.0f);
                WriteF32(rdram, al + 0x558u, 0.0f);
                if (std::isfinite(ad.grabSavedSpeed) && ad.grabSavedSpeed > 0.1f && ad.grabSavedSpeed <= 2.0f)
                    WriteF32(rdram, al + 0x5a8u, ad.grabSavedSpeed);
                rdram[al + 0x2f4u] = 0u;
                rdram[al + 0x2f5u] = 0u;
                rdram[al + 0x2f6u] = 0u;
                rdram[al + 0x2f7u] = 0u;
                if (ad.solidDisabled && ctx && runtime)
                {
                    SetObjCollisionSolidActive(rdram, ctx, runtime, al, true);
                    ad.solidDisabled = false;
                }
            }
            if (rdram && prevGrabber != 0u && ctx && runtime && IsEmInManageList(rdram, prevGrabber))
                SetObjCollisionSolidActive(rdram, ctx, runtime, prevGrabber, true);
            ad.grabbedByEm = 0u;
            ad.grabberStartF5 = 0u;
            ad.grabProxyF6 = 1u;
            ad.grabPhase = 0u;
            ad.grabFlinchStep = 0u;
            ad.grabStartMotIdx = -1;
            ad.grabLoopMotIdx = -1;
            ad.grabFinishMotIdx = -1;
            ad.grabEscapeMotIdx = -1;
            ad.grabYawOff = 0.0f;
            ad.grabAnimStarted = false;
            ad.grabFallbackHold = false;
            ad.grabCooldownUntilMs = nowMs + 3500;
        }

        // Cleanly exits a hostile grabber enemy out of its hold state (2f4=0, 2f5=76..100 or startF5)
        // when its caught Allied Demon dies, expires, is dismissed, or times out — prevents holding/hitting air!
        void ReleaseGrabberFromHold(uint8_t *rdram, uint32_t grabberEm, uint8_t expectedStartF5)
        {
            if (!rdram || grabberEm == 0u || !IsEmInManageList(rdram, grabberEm) || !ValidRdram(grabberEm, 0x570u))
                return;
            if ((ReadU32(rdram, grabberEm + 0x250u) & 0x80000000u) != 0u || ReadI16(rdram, grabberEm + 0x54au) <= 0)
                return;
            const uint8_t gf4 = ReadU8(rdram, grabberEm + 0x2f4u);
            const uint8_t gf5 = ReadU8(rdram, grabberEm + 0x2f5u);
            const bool inGrabState = (gf4 == 0u) &&
                                     ((gf5 >= 76u && gf5 <= 100u) ||
                                      (expectedStartF5 != 0u && gf5 == expectedStartF5));
            if (inGrabState)
            {
                rdram[grabberEm + 0x2f4u] = 0u;
                rdram[grabberEm + 0x2f5u] = 0u;
                rdram[grabberEm + 0x2f6u] = 0u;
                rdram[grabberEm + 0x2f7u] = 0u;
                WriteF32(rdram, grabberEm + 0x550u, 0.0f);
                WriteF32(rdram, grabberEm + 0x554u, 0.0f);
                WriteF32(rdram, grabberEm + 0x558u, 0.0f);
            }
        }

        // Returns true if a hostile enemy is currently in ANY state that MUST interact ONLY with realPl
        // (never g_allyProxyAddr!):
        //   1) em+0x2f4 != 0: Hit reaction, Dizzy, Knockdown, Paired Player Pummel/Spank/Suplex/Choke/Stomp
        //      victim (2f4=1, 2f5=28..39), Death (2f4=2), or Boss/Special paired states (2f4=5..11)!
        //   2) realPl is executing a paired Circle action (Pummel/Spank/Suplex/Choke/Stomp: 2f4=0, 2f5=0x11/0x14/0x38..0x46)
        //      or being grabbed by emAddr (2f4=1) with pl+0x640 == emAddr or pl+0x694 == emAddr!
        //   3) emAddr is in an active grabber state (2f4=0, 2f5=76..100) holding realPl (not an Ally)!
        bool IsHostileLockedWithRealPlayer(const uint8_t *rdram, uint32_t emAddr, uint32_t realPl,
                                           bool activelyHoldingAlly)
        {
            if (!rdram || !ValidRdram(emAddr, 0x300u) || !ValidRdram(realPl, 0x6a0u))
                return false;
            const uint8_t emF4 = ReadU8(rdram, emAddr + 0x2f4u);
            const uint8_t emF5 = ReadU8(rdram, emAddr + 0x2f5u);
            if (emF4 != 0u)
                return true;

            const uint8_t plF4 = ReadU8(rdram, realPl + 0x2f4u);
            const uint8_t plF5 = ReadU8(rdram, realPl + 0x2f5u);
            const uint32_t plTgt640 = ReadU32(rdram, realPl + 0x640u);
            const uint32_t plGrab694 = ReadU32(rdram, realPl + 0x694u);
            // Only lock an enemy in emF5=76..100 to realPl when realPl is ACTUALLY being caught/held
            // (never when realPl is free — prevents pre-catch grab charges/approaches from snapping off Allies!).
            if (!activelyHoldingAlly && emF5 >= 76u && emF5 <= 100u &&
                plF4 == 1u &&
                (plGrab694 == emAddr || ReadU8(rdram, kAddrEmManage + 0x53cu) != 0u))
                return true;
            const bool plInPairedCircle = (plF4 == 0u) &&
                                          (plF5 == 0x11u || plF5 == 0x14u ||
                                           (plF5 >= 0x38u && plF5 <= 0x46u));
            const bool plInCaughtOrSpecial = (plF4 != 0u);
            if (plGrab694 == emAddr && (plInPairedCircle || plInCaughtOrSpecial))
                return true;
            if (plTgt640 == emAddr && plInPairedCircle)
                return true;
            return false;
        }

        // Returns true if a hostile enemy is actively being Pummeled/Spanked/Suplexed/Choked/Stomped by realPl,
        // so Allied Demons leave it alone instead of walking on top of Vex mid-Circle-action!
        bool IsHostileInPlayerCircleAction(const uint8_t *rdram, uint32_t emAddr, uint32_t realPl)
        {
            if (!rdram || !ValidRdram(emAddr, 0x300u) || !ValidRdram(realPl, 0x6a0u))
                return false;
            const uint8_t emF4 = ReadU8(rdram, emAddr + 0x2f4u);
            const uint8_t emF5 = ReadU8(rdram, emAddr + 0x2f5u);
            if (emF4 == 1u && emF5 >= 28u && emF5 <= 39u)
                return true;
            const uint8_t plF4 = ReadU8(rdram, realPl + 0x2f4u);
            const uint8_t plF5 = ReadU8(rdram, realPl + 0x2f5u);
            const bool plInPairedCircle = (plF4 == 0u) &&
                                          (plF5 == 0x11u || plF5 == 0x14u ||
                                           (plF5 >= 0x38u && plF5 <= 0x46u));
            if (plInPairedCircle &&
                (ReadU32(rdram, realPl + 0x640u) == emAddr || ReadU32(rdram, realPl + 0x694u) == emAddr))
                return true;
            return false;
        }

        void ForceReleaseAllyEm(uint8_t *rdram, void *ctx, void *runtime, uint32_t em)
        {
            if (!rdram || !ctx || !runtime || !g_fnEmManageReleaseEm || em == 0u)
                return;
            if (!IsEmInManageList(rdram, em))
                return;
            const uint32_t prevLock = ReadU32(rdram, kAddrHeapLockFlags);
            if (prevLock & 0x00180000u)
                WriteU32(rdram, kAddrHeapLockFlags, prevLock & ~0x00180000u);
            {
                ScopedAllyReleaseGuard releaseGuard;
                CallGuestFn(g_fnEmManageReleaseEm, kFnEmManageReleaseEm,
                            rdram, ctx, runtime, kAddrEmManage, em);
            }
            if (prevLock & 0x00180000u)
                WriteU32(rdram, kAddrHeapLockFlags, prevLock);
            if (IsEmInManageList(rdram, em) && ValidRdram(em, 0x550u))
            {
                TrackDyingAllyAddr(em);
                WriteI16(rdram, em + 0x54au, 0);
                WriteU32(rdram, em + 0x250u, ReadU32(rdram, em + 0x250u) | 0x80000000u);
            }
        }

        void DismissAllAllyDemons(uint8_t *rdram, void *ctx, void *runtime, bool playSe)
        {
            RestoreActiveAllyHideScope();
            std::vector<uint32_t> toRelease;
            const int count = g_allyDemonCount;
            for (int i = 0; i < count; ++i)
            {
                if (rdram && g_allyDemons[i].grabbedByEm != 0u)
                    ReleaseGrabberFromHold(rdram, g_allyDemons[i].grabbedByEm, g_allyDemons[i].grabberStartF5);
                if (g_allyDemons[i].objAddr != 0u)
                    toRelease.push_back(g_allyDemons[i].objAddr);
            }
            g_allyDemonCount = 0;
            g_activeAllyDemon = 0u;

            // Also sweep any orphaned Allied Demons still in cEmManage so Dismiss ALWAYS clears 100% of them!
            if (rdram && ValidRdram(kAddrEmManage, 0x510u))
            {
                uint32_t node = ReadU32(rdram, kAddrEmManage + 0x500u);
                for (int guard = 0; guard < 128 && ValidRdram(node, 0x14u); ++guard)
                {
                    const uint32_t em = ReadU32(rdram, node + 0x08u);
                    node = ReadU32(rdram, node + 0x04u);
                    if (em != 0u && IsOrphanedAllyDemon(rdram, em))
                    {
                        bool dup = false;
                        for (uint32_t prev : toRelease)
                            if (prev == em) { dup = true; break; }
                        if (!dup)
                            toRelease.push_back(em);
                    }
                }
            }

            if (toRelease.empty())
                return;

            if (rdram && ctx && runtime && g_fnEmManageReleaseEm)
            {
                for (uint32_t em : toRelease)
                    ForceReleaseAllyEm(rdram, ctx, runtime, em);
                if (playSe)
                {
                    TriggerCapeSurge(0.34f);
                    PlaySummonerSe(rdram, ctx, runtime, 0x0017u);
                }
            }
            SyncAllyStateToRdram(rdram);
            UpdateSummonHudStatus();
            std::fprintf(stderr, "[char-mod] vex-summon: dismissed %zu allied demon(s)\n", toRelease.size());
            std::fflush(stderr);
        }

        // Direct zero-DVD-yield em/em20.dat mounter: copies raw em/em20.dat from ISO cache into
        // Heap 2 via cHeap_allocFirstFit and populates a verified 0x5c-byte cDataSlot entry
        // directly (ZERO cDvd_ReadAlloc / CRI ADX semaphore calls, ZERO yields, 1ms instant mount!).
        int64_t g_em20RetryAfterMs = 0;

        void StepEm20AsyncPreloader(uint8_t *rdram, void *ctx, void *runtime)
        {
            if (HasSwappedCutsceneActor())
                return;
            const int64_t now = NowMonoMs();
            if (now < g_em20RetryAfterMs)
                return;

            const uint32_t slotsBase = ReadU32(rdram, kAddrDataManager + 0x08u);
            const int32_t slotCount = ReadI32(rdram, kAddrDataManager + 0x04u);
            if (!ValidRdram(slotsBase, 0x5cu) || slotCount <= 0 || slotCount > 256)
                return;

            // Check if em/em20.dat (objId=0x220) is ALREADY mounted & valid in cDataManager!
            int existingIdx = -1;
            int freeIdx = -1;
            int freeCount = 0;
            for (int i = 0; i < slotCount; ++i)
            {
                const uint32_t sp = slotsBase + static_cast<uint32_t>(i) * 0x5cu;
                if (!ValidRdram(sp, 0x5cu))
                    continue;
                const uint32_t state = ReadU32(rdram, sp + 0x00u);
                const int32_t refCnt = ReadI32(rdram, sp + 0x04u);
                const uint32_t flags = ReadU32(rdram, sp + 0x08u);
                const uint32_t dataPtr = ReadU32(rdram, sp + 0x10u);
                const uint32_t objId = ReadU32(rdram, sp + 0x20u);
                const bool used = (refCnt != 0) || ((flags & 1u) != 0u) || (dataPtr != 0u);
                if (used && state == 2u && objId == kDemonObjIdEm20 && ValidRdram(dataPtr, 0x1000u))
                {
                    existingIdx = i;
                    break;
                }
                // Mount into the LAST free cDataManager slot so Vex's preloaded em/em20.dat
                // never precedes or shadows a stage's native 0x209/0x223 demon-emerge slots!
                if (!used)
                {
                    freeIdx = i;
                    ++freeCount;
                }
            }

            if (existingIdx >= 0)
            {
                const uint32_t sp = slotsBase + static_cast<uint32_t>(existingIdx) * 0x5cu;
                g_em20SlotPtr = sp;
                const int32_t existingRc = ReadI32(rdram, sp + 0x04u);
                const uint32_t existingDp = ReadU32(rdram, sp + 0x10u);
                const uint32_t existingHp = ReadU32(rdram, sp + 0x14u);
                // Re-adopt our own pinned em/em20.dat buffer after a save-state load so OOM eviction
                // knows about it, while NEVER adopting native game-loaded em/em20.dat (rc >= 1)!
                if (existingRc == -100 && existingHp == 0u && existingDp >= 0x1020u &&
                    ValidRdram(existingDp - 0x20u, 0x20u))
                {
                    const uint32_t ownerHp = ReadU32(rdram, existingDp - 0x20u);
                    if (IsBlockLiveInHeap(rdram, ownerHp, existingDp))
                    {
                        g_em20BufAddr = existingDp;
                        g_em20OwnerHeap = ownerHp;
                    }
                }
                if (g_em20LoadState != 3)
                {
                    g_em20LoadState = 3;
                    std::fprintf(stderr,
                                 "[char-mod] vex-summon: em/em20.dat READY in cDataManager (slot=%d @ 0x%08x buf=0x%08x rc=%d)\n",
                                 existingIdx, g_em20SlotPtr, existingDp, existingRc);
                    std::fflush(stderr);
                    UpdateSummonHudStatus();
                }
                return;
            }

            // No ready em/em20.dat slot currently exists in cDataManager -> never keep stale state==3!
            if (g_em20LoadState == 3)
            {
                g_em20LoadState = 0;
                g_em20SlotPtr = 0u;
                UpdateSummonHudStatus();
            }

            // Not mounted yet -> fetch cached em/em20.dat from ISO (async background disk read)
            const std::vector<uint8_t> *em20 = IsoModelGetEm20Dat(true);
            if (!em20 || em20->size() < 0x10000u)
            {
                g_em20LoadState = 1;
                UpdateSummonHudStatus();
                return;
            }
            // Never occupy the last free cDataManager slot (e.g. Stage 8-6 r806.rel only has
            // 2 slots and reserves the last one for Azel 0x0256!). Leave >= 1 slot free for native actors.
            if (freeIdx < 0 || freeCount < 2)
            {
                g_em20RetryAfterMs = now + 1500;
                return;
            }

            const uint32_t sz = AlignUp32(static_cast<uint32_t>(em20->size()), 128u);
            uint32_t buf = 0u;
            uint32_t ownerHeap = 0u;
            const char *heapLabel = "REUSED";

            // Reuse existing intact pinned em/em20.dat buffer ONLY if it is genuinely still allocated in its owner heap!
            if (g_em20BufAddr != 0u &&
                IsBlockLiveInHeap(rdram, g_em20OwnerHeap, g_em20BufAddr) &&
                ValidRdram(g_em20BufAddr, sz) &&
                std::memcmp(rdram + g_em20BufAddr, em20->data(), 64u) == 0)
            {
                buf = g_em20BufAddr;
                ownerHeap = g_em20OwnerHeap;
                heapLabel = (ownerHeap == 0x00754200u) ? "HEAP0-IMMORTAL-REUSE" : "REUSED";
            }
            else if (g_fnHeapAllocDirect || g_fnHeapAlloc)
            {
                // Priority: Heap 0 (boot-only immortal 6.69MB!) -> Heap 2 (128 KB reserve, or 48 KB tight-stage fallback
                // since HookHeapAllocSpill rescues subsequent small allocs & HookSetupModel falls back to vanilla TM3!).
                // NEVER touch Heap 1 (CRI ADX BGM/Voice sound heap!) or Heap 3 (Pause/Shop UI heap!).
                struct HeapCand { uint32_t addr; const char *name; uint32_t minReserve; };
                const HeapCand cands[3] = {
                    {0x00754200u, "HEAP0-IMMORTAL", 0x4000u},
                    {kAddrHeap2Struct, "HEAP2",     0x20000u},
                    {kAddrHeap2Struct, "HEAP2-TIGHT", 0xC000u},
                };
                const uint32_t prevLock = ReadU32(rdram, kAddrHeapLockFlags);
                if (prevLock & 0x00180000u)
                    WriteU32(rdram, kAddrHeapLockFlags, prevLock & ~0x00180000u);
                for (int hi = 0; hi < 3; ++hi)
                {
                    uint32_t hn = 0, hm = 0, ht = 0;
                    InspectHeapFree(rdram, cands[hi].addr, hn, hm, ht);
                    if (hm < sz + cands[hi].minReserve)
                        continue;
                    uint32_t alloc = 0u;
                    if (g_fnHeapAllocDirect)
                    {
                        alloc = CallGuestFn(g_fnHeapAllocDirect, kFnHeapAllocDirect,
                                            rdram, ctx, runtime, cands[hi].addr, sz, 64u);
                    }
                    else
                    {
                        alloc = CallGuestFn(g_fnHeapAlloc, kFnHeapAlloc,
                                            rdram, ctx, runtime, sz, 64u, cands[hi].addr);
                    }
                    if (alloc != 0u && ValidRdram(alloc, sz))
                    {
                        buf = alloc;
                        ownerHeap = cands[hi].addr;
                        heapLabel = cands[hi].name;
                        break;
                    }
                }
                if (prevLock & 0x00180000u)
                    WriteU32(rdram, kAddrHeapLockFlags, prevLock);

                if (buf == 0u)
                {
                    uint32_t n0=0,m0=0,t0=0, n1=0,m1=0,t1=0, n2=0,m2=0,t2=0, n3=0,m3=0,t3=0;
                    InspectHeapFree(rdram, 0x00754200u, n0, m0, t0);
                    InspectHeapFree(rdram, 0x00754210u, n1, m1, t1);
                    InspectHeapFree(rdram, kAddrHeap2Struct, n2, m2, t2);
                    InspectHeapFree(rdram, 0x00754230u, n3, m3, t3);
                    g_em20RetryAfterMs = now + 1500;
                    std::fprintf(stderr,
                                 "[char-mod] vex-summon: Heap alloc (%u B) deferred (h0Max=%u h1Max=%u h2Max=%u h3Max=%u)\n",
                                 sz, m0, m1, m2, m3);
                    std::fflush(stderr);
                    return;
                }
                std::memcpy(rdram + buf, em20->data(), em20->size());
                g_em20BufAddr = buf;
                g_em20OwnerHeap = ownerHeap;
            }
            else
            {
                return;
            }

            // Populate exact verified 0x5c-byte cDataSlot layout (SLUS_215.03 0x1ff180 / 0x1ff238 / 0x1ff540):
            const uint32_t sp = slotsBase + static_cast<uint32_t>(freeIdx) * 0x5cu;
            std::memset(rdram + sp, 0, 0x5cu);
            WriteU32(rdram, sp + 0x00u, 2u);                      // state = READY
            WriteU32(rdram, sp + 0x04u, static_cast<uint32_t>(-100)); // refCount = pinned (-100)
            WriteU32(rdram, sp + 0x08u, 0u);                      // flags = not loading
            WriteU32(rdram, sp + 0x0cu, static_cast<uint32_t>(em20->size())); // fileSize
            WriteU32(rdram, sp + 0x10u, buf);                     // dataPtr
            WriteU32(rdram, sp + 0x14u, 0u);                      // heapPtr=0 (guarded by HookHeapFreeGuard!)
            WriteU32(rdram, sp + 0x18u, 0u);                      // seQueueCnt = 0
            WriteU32(rdram, sp + 0x1cu, 0u);                      // dvdHandle = 0
            WriteU32(rdram, sp + 0x20u, kDemonObjIdEm20);         // objId = 0x0220 (em/em20.dat)
            for (uint32_t k = 0; k < 10u; ++k)
                WriteU32(rdram, sp + 0x24u + k * 4u, 0xffffffffu); // seHandles[0..9] = -1 (valid empty)

            g_em20SlotPtr = sp;
            g_em20LoadState = 3;
            uint32_t n0=0,m0=0,t0=0, n1=0,m1=0,t1=0, n2=0,m2=0,t2=0, n3=0,m3=0,t3=0;
            InspectHeapFree(rdram, 0x00754200u, n0, m0, t0);
            InspectHeapFree(rdram, 0x00754210u, n1, m1, t1);
            InspectHeapFree(rdram, kAddrHeap2Struct, n2, m2, t2);
            InspectHeapFree(rdram, 0x00754230u, n3, m3, t3);
            std::fprintf(stderr,
                         "[char-mod] vex-summon: DIRECT-MOUNTED em/em20.dat (%zu B) -> slot=%d @ 0x%08x buf=0x%08x (%s | h0=%u h1=%u h2=%u h3=%u) READY!\n",
                         em20->size(), freeIdx, sp, buf, heapLabel, m0, m1, m2, m3);
            std::fflush(stderr);
            UpdateSummonHudStatus();
        }

        bool TrySpawnAllyDemon(uint8_t *rdram, void *ctx, void *runtime, uint32_t kind, bool freeTrigger)
        {
            if (!rdram || !ctx || !runtime || !g_fnEmManageEntryEm || !g_fnEmManageReleaseEm)
                return false;
            if (HasSwappedCutsceneActor())
                return false;
            if (g_summonSetParamAddr == 0u || !ValidRdram(g_summonSetParamAddr, 0x40u))
                return false;
            const uint32_t plAddr = ReadU32(rdram, kAddrPlayerPtr);
            if (!ValidRdram(plAddr, 0x1680u))
                return false;
            const uint32_t plPosPtr = ReadU32(rdram, plAddr + 0xf0u);
            if (!ValidRdram(plPosPtr, 12u))
                return false;

            const int64_t now = NowMonoMs();
            if (!freeTrigger && now < g_summonCooldownUntilMs)
                return false;

            // Always verify cDataManager has em/em20.dat mounted & live right before EntryEm!
            StepEm20AsyncPreloader(rdram, ctx, runtime);
            const uint32_t em20Ready = g_fnDataMgrIsLoaded
                                           ? CallGuestFn(g_fnDataMgrIsLoaded, kFnDataMgrIsLoaded,
                                                         rdram, ctx, runtime, kAddrDataManager, kDemonObjIdEm20)
                                           : 0u;
            if (g_em20LoadState != 3 || em20Ready == 0u)
            {
                g_queuedSummonKind = kind;
                g_queuedSummonFree = freeTrigger;
                return false;
            }

            // If already at max active allies (2), gracefully replace the oldest ally!
            if (g_allyDemonCount >= kMaxAllyDemons)
            {
                const uint32_t oldest = g_allyDemons[0].objAddr;
                if (g_allyDemons[0].grabbedByEm != 0u)
                    ReleaseGrabberFromHold(rdram, g_allyDemons[0].grabbedByEm, g_allyDemons[0].grabberStartF5);
                for (int i = 0; i + 1 < g_allyDemonCount; ++i)
                    g_allyDemons[i] = g_allyDemons[i + 1];
                --g_allyDemonCount;
                if (oldest != 0u && IsEmInManageList(rdram, oldest))
                    ForceReleaseAllyEm(rdram, ctx, runtime, oldest);
            }

            const float plX = ReadF32(rdram, plPosPtr + 0u);
            const float plY = ReadF32(rdram, plPosPtr + 4u);
            const float plZ = ReadF32(rdram, plPosPtr + 8u);
            const float plYaw = ReadF32(rdram, plAddr + 0x104u);
            const float sinY = std::sin(plYaw);
            const float cosY = std::cos(plYaw);
            const float sideSign = (g_allyDemonCount == 0) ? 1.0f : -1.0f;
            const float spawnX = plX + sinY * 1.65f + cosY * (0.95f * sideSign);
            const float spawnY = plY + 0.04f;
            const float spawnZ = plZ + cosY * 1.65f - sinY * (0.95f * sideSign);

            // Populate verified Capcom 0x34-byte SetParam in Protected DLC Partition scratch
            // CRITICAL: SetParam+0x30 = 0x1e skips Capcom's Enemy Demon Awakening state (0x204374..0x2043b0 -> st2f5=4),
            // so summoning allies NEVER darkens the daytime sky, NEVER hijacks battle BGM, and spawns combat-ready!
            std::memset(rdram + g_summonSetParamAddr, 0, 0x40u);
            WriteU32(rdram, g_summonSetParamAddr + 0x00u, kDemonObjIdEm20);
            WriteF32(rdram, g_summonSetParamAddr + 0x10u, spawnX);
            WriteF32(rdram, g_summonSetParamAddr + 0x14u, spawnY);
            WriteF32(rdram, g_summonSetParamAddr + 0x18u, spawnZ);
            WriteF32(rdram, g_summonSetParamAddr + 0x20u, plYaw);
            WriteU32(rdram, g_summonSetParamAddr + 0x24u, 0u);
            WriteU32(rdram, g_summonSetParamAddr + 0x28u, kind);
            WriteU32(rdram, g_summonSetParamAddr + 0x2cu, 0u);
            rdram[g_summonSetParamAddr + 0x30u] = 0x1eu; // Skip Demon Awakening / Dark Sky!
            rdram[g_summonSetParamAddr + 0x31u] = 0xffu; // Dynamic non-RoomSave spawn

            bool entryDone = false;
            uint32_t emAddr = 0u;
            const uint32_t prevLock = ReadU32(rdram, kAddrHeapLockFlags);
            {
                struct EntryGuard
                {
                    uint8_t *mem;
                    int &c;
                    uint32_t prevKind;
                    uint32_t savedLock;
                    EntryGuard(uint8_t *r, int &v, uint32_t k, uint32_t lockVal)
                        : mem(r), c(v), prevKind(g_summonActiveKind), savedLock(lockVal)
                    {
                        ++c;
                        g_summonActiveKind = k;
                        if (savedLock & 0x00180000u)
                            WriteU32(mem, kAddrHeapLockFlags, savedLock & ~0x00180000u);
                    }
                    ~EntryGuard()
                    {
                        if (savedLock & 0x00180000u)
                            WriteU32(mem, kAddrHeapLockFlags, savedLock);
                        g_summonActiveKind = prevKind;
                        --c;
                    }
                } eg(rdram, g_inSummonEntryEm, kind, prevLock);
                emAddr = CallGuestFn(g_fnEmManageEntryEm, kFnEmManageEntryEm,
                                     rdram, ctx, runtime,
                                     kAddrEmManage, g_summonSetParamAddr, 0u, 0u,
                                     0u, 0u, 0u, 0x100u, &entryDone);
            }
            if (!entryDone || !ValidRdram(emAddr, 0x700u))
            {
                int freeEmSlot = -1;
                for (int si = 0; si < 64; ++si)
                {
                    if (ReadU8(rdram, kAddrEmManage + static_cast<uint32_t>(si) * 0x14u + 0x10u) == 0u)
                    {
                        freeEmSlot = si;
                        break;
                    }
                }
                auto vecInfo = [&](uint32_t addr, uint32_t &sz, uint32_t &cap) {
                    sz = cap = 0u;
                    const uint32_t p = ReadU32(rdram, addr);
                    if (ValidRdram(p, 16u))
                    {
                        const uint32_t b = ReadU32(rdram, p + 4u);
                        const uint32_t e = ReadU32(rdram, p + 8u);
                        const uint32_t c = ReadU32(rdram, p + 12u);
                        sz = (e >= b) ? ((e - b) >> 2u) : 0u;
                        cap = (c >= b) ? ((c - b) >> 2u) : 0u;
                    }
                };
                uint32_t sz0 = 0, cap0 = 0, sz1 = 0, cap1 = 0;
                vecInfo(0x00754c30u, sz0, cap0);
                vecInfo(0x00754c58u, sz1, cap1);
                uint32_t h2n = 0, h2m = 0, h2t = 0;
                InspectHeapFree(rdram, kAddrHeap2Struct, h2n, h2m, h2t);
                const uint32_t sp = g_em20SlotPtr;
                const uint32_t sSt = ValidRdram(sp, 0x5cu) ? ReadU32(rdram, sp + 0x00u) : 0xdeadbeefu;
                const uint32_t sRef = ValidRdram(sp, 0x5cu) ? ReadU32(rdram, sp + 0x04u) : 0u;
                const uint32_t sPtr = ValidRdram(sp, 0x5cu) ? ReadU32(rdram, sp + 0x10u) : 0u;
                const uint32_t sId = ValidRdram(sp, 0x5cu) ? ReadU32(rdram, sp + 0x20u) : 0u;
                std::fprintf(stderr,
                             "[char-mod] vex-summon WARNING: EntryEm(kind=0x%x) failed (done=%d ret=0x%08x prevLock=0x%08x "
                             "em20Ready=%u emCnt=%u freeEm=%d v4c30=%u/%u v4c58=%u/%u h2Max=%u slot(st=%u ref=%d ptr=0x%08x id=0x%x))\n",
                             kind, entryDone ? 1 : 0, emAddr, prevLock, em20Ready,
                             ReadU32(rdram, kAddrEmManage + 0x508u), freeEmSlot,
                             sz0, cap0, sz1, cap1, h2m, sSt, static_cast<int32_t>(sRef), sPtr, sId);
                std::fflush(stderr);
                return false;
            }

            AllyDemon &ad = g_allyDemons[g_allyDemonCount++];
            ad = AllyDemon{};
            ad.objAddr = emAddr;
            ad.kind = kind;
            ad.spawnMs = now;
            ad.expireMs = now + kAllyLifetimeMs;
            ad.lastTarget = 0u;
            ad.hpBoosted = false;

            // Activate combat-ready Demon flags (normally set at end of awakening 0x26eb00),
            // hide floating red overhead Enemy HP bar (func_0028EDD0 @ 0x28ee38 skips draw when em+0x616!=0!),
            // and block instant teleport!
            WriteU32(rdram, emAddr + 0x250u, ReadU32(rdram, emAddr + 0x250u) | 0x10u);
            WriteF32(rdram, emAddr + 0x1704u, 1.0f);
            rdram[emAddr + 0x2f4u] = 0u;
            rdram[emAddr + 0x2f5u] = 0u;
            rdram[emAddr + 0x2f6u] = 0u;
            rdram[emAddr + 0x2f7u] = 0u;
            rdram[emAddr + 0x616u] = 1u; // Hide overhead red Enemy HP bar!
            WriteU32(rdram, emAddr + 0x5f4u, 240u);

            // Boost ally vitality by 1.5x so allies feel reliable & heroic in real brawls
            const int16_t rawHp = ReadI16(rdram, emAddr + 0x54au);
            if (rawHp > 0)
            {
                const int16_t boosted = static_cast<int16_t>(std::min<int>(1200, (static_cast<int>(rawHp) * 3) / 2));
                WriteI16(rdram, emAddr + 0x548u, boosted);
                WriteI16(rdram, emAddr + 0x54au, boosted);
                ad.hpBoosted = true;
            }

            if (!freeTrigger)
                g_summonCooldownUntilMs = now + kSummonCooldownMs;
            g_recentSummonFlashUntilMs = now + 1300;
            TriggerCapeSurge(0.58f);
            PlaySummonerSe(rdram, ctx, runtime, 0x0019u);
            // Crisp non-darkening fiery spark burst right at spawn location (no dusty 0x10 or screen-blinding 0x3d!)
            SpawnFireVfxAt(rdram, ctx, runtime, spawnX, spawnY + 0.70f, spawnZ, 0u, 0x4fu, 0.58f);

            // Seamless Summon Chant: when Vex is standing idle (st2f4==0 && st2f5==0), play Vex's
            // bespoke 28-frame summon_chant MOT with instant 0-frame cancel into walk/attack/dodge!
            // When mid-combo or running, instant-cast with zero interruption!
            const uint8_t st2f4 = ReadU8(rdram, plAddr + 0x2f4u);
            const uint8_t st2f5 = ReadU8(rdram, plAddr + 0x2f5u);
            if (!freeTrigger && st2f4 == 0u && st2f5 == 0u && g_origPlayMotion)
            {
                g_vexOpenPalmUntilMs = now + 780;
                auto chIt = g_boundSlotMots.find(kSlotSummonChant);
                if (chIt != g_boundSlotMots.end() &&
                    ValidRdram(chIt->second.motRdramAddr, 32u) &&
                    std::memcmp(rdram + chIt->second.motRdramAddr, "mtb3", 4) == 0)
                {
                    CallGuestFn(g_origPlayMotion, kFnPlayMotion, rdram, ctx, runtime,
                                plAddr, chIt->second.motRdramAddr, 0u, 0u);
                }
            }

            SyncAllyStateToRdram(rdram);
            UpdateSummonHudStatus();
            std::fprintf(stderr,
                         "[char-mod] vex-summon SPAWNED: %s (kind=0x%x) em=0x%08x hp=%d allies=%d/%d pos=(%.2f,%.2f,%.2f)%s\n",
                         DemonKindName(kind), kind, emAddr, static_cast<int>(ReadI16(rdram, emAddr + 0x54au)),
                         g_allyDemonCount, kMaxAllyDemons, spawnX, spawnY, spawnZ,
                         freeTrigger ? " [SYNERGY-FREE]" : "");
            // Log active hostile enemies once per spawn burst (capped) so combat telemetry shows exact positions/IDs
            static uint32_t s_arenaDumpCount = 0u;
            if (s_arenaDumpCount < 6u)
            {
                ++s_arenaDumpCount;
                uint32_t hNode = ReadU32(rdram, kAddrEmManage + 0x500u);
                int hIdx = 0;
                for (int g = 0; g < 128 && ValidRdram(hNode, 0x14u); ++g)
                {
                    const uint32_t cand = ReadU32(rdram, hNode + 0x08u);
                    hNode = ReadU32(rdram, hNode + 0x04u);
                    if (cand == 0u || IsAllyDemon(cand) || !ValidRdram(cand, 0x570u))
                        continue;
                    const uint32_t fl = ReadU32(rdram, cand + 0x250u);
                    const int16_t chp = ReadI16(rdram, cand + 0x54au);
                    const uint16_t coid = ReadU16(rdram, cand + 0x2feu);
                    const uint32_t ckind = ReadU32(rdram, cand + 0x564u);
                    const uint32_t cp = ReadU32(rdram, cand + 0xf0u);
                    const float cx = ValidRdram(cp, 12u) ? ReadF32(rdram, cp + 0u) : 0.0f;
                    const float cy = ValidRdram(cp, 12u) ? ReadF32(rdram, cp + 4u) : 0.0f;
                    const float cz = ValidRdram(cp, 12u) ? ReadF32(rdram, cp + 8u) : 0.0f;
                    if (hIdx < 10)
                    {
                        std::fprintf(stderr,
                                     "[char-mod] vex-arena hostile[%d]: em=0x%08x oid=0x%04x kind=0x%x hp=%d fl=0x%x pos=(%.1f,%.1f,%.1f) dist=%.1fm\n",
                                     hIdx, cand, coid, ckind, static_cast<int>(chp), fl, cx, cy, cz,
                                     std::hypot(cx - plX, cz - plZ));
                    }
                    ++hIdx;
                }
            }
            std::fflush(stderr);
            return true;
        }

        // Launches a real native PS2 flying Demon Fireball (cOmbe objId=0x03be) straight out of
        // Vex's transformed Demon Arm using Capcom's exact cPl/cEm20 projectile pipeline
        // (CreateObj(0x3be) -> cOmbe::Init -> cOmbe::Setup @ 0x1bb548 with Bank 0 subtypes 0x29/0x2a)!
        // Uses Player/Ally team=0 + m_ignoreObj=realPl so it explodes on hostile enemies ONLY
        // (100% zero friendly fire on Vex or Allied Demons!) and works even with 0 Allies summoned!
        bool SpawnOneVexFireball(uint8_t *rdram, void *ctx, void *runtime,
                                 uint32_t plAddr, float aimYaw, float aimPitch,
                                 uint32_t customPwr, bool giantOrb)
        {
            if (!rdram || !ctx || !runtime || !g_origCreateObj || !g_fnOmbeSetup)
                return false;
            if (!ValidRdram(plAddr, 0x1680u) || g_summonSetParamAddr == 0u ||
                !ValidRdram(g_summonSetParamAddr + 0x100u, 0x20u))
                return false;
            const uint32_t plPosPtr = ReadU32(rdram, plAddr + 0xf0u);
            if (!ValidRdram(plPosPtr, 12u))
                return false;

            const float plX = ReadF32(rdram, plPosPtr + 0u);
            const float plY = ReadF32(rdram, plPosPtr + 4u);
            const float plZ = ReadF32(rdram, plPosPtr + 8u);
            const float sx = plX + std::sin(aimYaw) * 0.90f;
            const float sy = plY + 1.18f;
            const float sz = plZ + std::cos(aimYaw) * 0.90f;

            // Speed 0.62f/tick (~18.6 m/s) matches the authentic dramatic flight speed of in-game Demon fireballs!
            const float speed = giantOrb ? 0.56f : 0.64f;
            const float vx = std::sin(aimYaw) * speed;
            const float vy = aimPitch * speed;
            const float vz = std::cos(aimYaw) * speed;

            bool createdOk = false;
            const uint32_t prevLock = ReadU32(rdram, kAddrHeapLockFlags);
            if (prevLock & 0x00180000u)
                WriteU32(rdram, kAddrHeapLockFlags, prevLock & ~0x00180000u);
            const uint32_t ombe = CallGuestFn(g_origCreateObj, kFnCreateObj,
                                              rdram, ctx, runtime,
                                              0x03beu, 0xffffu, 0u, 0u, 0u, 0u, 0u, 0xc0u, &createdOk);
            if (prevLock & 0x00180000u)
                WriteU32(rdram, kAddrHeapLockFlags, prevLock);

            if (!createdOk || !ValidRdram(ombe, 0x640u))
                return false;

            // Register BEFORE cOmbe::Init so HookCreateDamageGive & HookDamageSetTeam & HookDamageGiveCheck
            // immediately recognize this fireball as Vex's (team=0, m_ignoreObj=plAddr, balanced customPwr)!
            TrackAllyChildObj(ombe, true, customPwr, giantOrb);

            // Call cOmbe::Init via vtable +0x40/+0x44 (exact match to 0x12beb0 & 0x26da54!)
            const uint32_t vtbl = ReadU32(rdram, ombe + 0x214u);
            if (ValidRdram(vtbl, 0x48u))
            {
                const int16_t thisAdj = static_cast<int16_t>(ReadU16(rdram, vtbl + 0x40u));
                const uint32_t initPc = ReadU32(rdram, vtbl + 0x44u);
                PfnPs2GuestFunc fnInit = nullptr;
                if (g_dispatchTable && initPc >= g_dispatchTableBase && initPc < g_dispatchTableEnd)
                {
                    const uint32_t idx = (initPc - g_dispatchTableBase) >> 2u;
                    if (idx < g_dispatchTableCount)
                        fnInit = g_dispatchTable[idx];
                }
                if (fnInit)
                {
                    CallGuestFn(fnInit, initPc, rdram, ctx, runtime,
                                static_cast<uint32_t>(static_cast<int32_t>(ombe) + static_cast<int32_t>(thisAdj)),
                                0u, 0u, 0u, 0u, 0u, 0u, 0xc0u);
                }
            }

            // Set spawn position at *(ombe+0xf0) and previous-pos raycast origin ombe+0x490, zero rot
            const uint32_t ombePos = ReadU32(rdram, ombe + 0xf0u);
            if (ValidRdram(ombePos, 12u))
            {
                WriteF32(rdram, ombePos + 0u, sx);
                WriteF32(rdram, ombePos + 4u, sy);
                WriteF32(rdram, ombePos + 8u, sz);
            }
            WriteF32(rdram, ombe + 0x490u, sx);
            WriteF32(rdram, ombe + 0x494u, sy);
            WriteF32(rdram, ombe + 0x498u, sz);
            WriteU32(rdram, ombe + 0x100u, 0u);
            WriteU32(rdram, ombe + 0x104u, 0u);
            WriteU32(rdram, ombe + 0x108u, 0u);

            // Write velocity vector into 16B-aligned Protected DLC Partition scratch and call cOmbe::Setup!
            // Subtype 0x13 = AUTHENTIC IN-GAME DEMON FIREBALL (Global Enemy Effect Bank 0x58, espId 0x40,
            // explosion bank 0x58 espId 0x41, straight-line flight 0x1b96f8, fiery launch hitType 0x41,
            // generous hitbox)! Bank 0x58 is registered globally at boot (0x305ad0) in EVERY stage!
            const uint32_t velScratch = g_summonSetParamAddr + 0x100u;
            WriteF32(rdram, velScratch + 0u, vx);
            WriteF32(rdram, velScratch + 4u, vy);
            WriteF32(rdram, velScratch + 8u, vz);
            WriteF32(rdram, velScratch + 12u, 0.0f);

            const uint32_t subtype = 0x13u;
            CallGuestFn(g_fnOmbeSetup, kFnOmbeSetup, rdram, ctx, runtime,
                        ombe, plAddr, velScratch, subtype, 0u, 0u, 0u, 0x100u);
            // Guarantee generous 5-second flight lifetime (0x624) until enemy/wall explosion!
            WriteF32(rdram, ombe + 0x624u, 150.0f);

            // Belt-and-suspenders: pin m_ignoreObj=plAddr & balanced customPwr on cOmbe's cDamageGive (+0x600)
            const uint32_t give = ReadU32(rdram, ombe + 0x600u);
            if (ValidRdram(give, 0x50u))
            {
                WriteU32(rdram, give + 0x38u, plAddr);
                WriteU32(rdram, give + 0x4cu, customPwr);
            }

            if (g_vexFireballLogCount < 40u)
            {
                ++g_vexFireballLogCount;
                std::fprintf(stderr,
                             "[char-mod] vex-fireball LAUNCHED: ombe=0x%08x sub=0x%02x pos=(%.2f,%.2f,%.2f) vel=(%.2f,%.2f,%.2f) pwr=%u\n",
                             ombe, subtype, sx, sy, sz, vx, vy, vz, customPwr);
                std::fflush(stderr);
            }
            return true;
        }

        void FirePendingVexFireballs(uint8_t *rdram, void *ctx, void *runtime, uint32_t plAddr, int64_t now)
        {
            if (g_pendingVexFireballAtMs == 0 || now < g_pendingVexFireballAtMs)
                return;
            const int count = g_pendingVexFireballCount;
            const uint32_t pwr = g_pendingVexFireballPwr;
            const bool giantCenter = g_pendingVexFireballGiant;
            g_pendingVexFireballAtMs = 0;
            g_pendingVexFireballCount = 0;
            if (count <= 0 || !ValidRdram(plAddr, 0x1680u))
                return;
            const uint32_t plPosPtr = ReadU32(rdram, plAddr + 0xf0u);
            if (!ValidRdram(plPosPtr, 12u))
                return;

            const float plX = ReadF32(rdram, plPosPtr + 0u);
            const float plY = ReadF32(rdram, plPosPtr + 4u);
            const float plZ = ReadF32(rdram, plPosPtr + 8u);
            const float plYaw = ReadF32(rdram, plAddr + 0x104u);

            // Soft auto-aim toward closest live hostile enemy in a generous ±66° forward cone (<= 26m)
            float baseYaw = plYaw;
            float basePitch = 0.0f;
            float bestDist = 26.0f;
            uint32_t node = ReadU32(rdram, kAddrEmManage + 0x500u);
            for (int guard = 0; guard < 128 && ValidRdram(node, 0x14u); ++guard)
            {
                const uint32_t cand = ReadU32(rdram, node + 0x08u);
                node = ReadU32(rdram, node + 0x04u);
                if (cand == 0u || IsAllyDemon(cand) || !ValidRdram(cand, 0x620u))
                    continue;
                if ((ReadU32(rdram, cand + 0x250u) & 0x80000000u) != 0u || ReadI16(rdram, cand + 0x54au) <= 0)
                    continue;
                if (!IsHostileEnemyTarget(rdram, cand))
                    continue;
                const uint32_t cp = ReadU32(rdram, cand + 0xf0u);
                if (!ValidRdram(cp, 12u))
                    continue;
                const float dx = ReadF32(rdram, cp + 0u) - plX;
                const float dy = (ReadF32(rdram, cp + 4u) + 1.05f) - (plY + 1.18f);
                const float dz = ReadF32(rdram, cp + 8u) - plZ;
                const float dist = std::hypot(dx, dz);
                if (dist < 0.8f || dist >= bestDist)
                    continue;
                const float ang = std::atan2(dx, dz);
                float diff = ang - plYaw;
                while (diff > 3.14159265f) diff -= 6.2831853f;
                while (diff < -3.14159265f) diff += 6.2831853f;
                if (std::fabs(diff) <= 1.15f)
                {
                    bestDist = dist;
                    baseYaw = ang;
                    basePitch = std::clamp(dy / std::max(1.5f, dist), -0.22f, 0.22f);
                }
            }

            // Crisp muzzle hellfire flash + launch SE at Vex's Demon Hand
            const float mx = plX + std::sin(baseYaw) * 0.80f;
            const float my = plY + 1.18f;
            const float mz = plZ + std::cos(baseYaw) * 0.80f;
            SpawnFireVfxAt(rdram, ctx, runtime, mx, my, mz, 0u, 0x4fu, giantCenter ? 0.95f : 0.75f);
            PlaySummonerSe(rdram, ctx, runtime, 0x0019u);
            TriggerCapeSurge(giantCenter ? 0.54f : 0.36f);

            if (count == 1)
            {
                SpawnOneVexFireball(rdram, ctx, runtime, plAddr, baseYaw, basePitch, pwr, giantCenter);
            }
            else
            {
                // 3-Way Demon Fireball Spread (center giant inferno + left/right ±14° orbs!)
                SpawnOneVexFireball(rdram, ctx, runtime, plAddr, baseYaw, basePitch, pwr + 8u, giantCenter);
                SpawnOneVexFireball(rdram, ctx, runtime, plAddr, baseYaw - 0.24f, basePitch, pwr, false);
                SpawnOneVexFireball(rdram, ctx, runtime, plAddr, baseYaw + 0.24f, basePitch, pwr, false);
            }
        }

        // Lightweight lifecycle pruner for active Vex Demon Fireballs (bank 0x58 espId 0x40 already
        // renders the complete authentic roaring in-game Demon Fireball & trailing flames natively!).
        void StepVexFireballTrails(uint8_t *rdram, void * /*ctx*/, void * /*runtime*/, int64_t /*now*/)
        {
            if (g_allyChildActiveCount <= 0)
                return;
            for (int i = 0; i < kMaxAllyChildObjs; ++i)
            {
                AllyChildEntry &e = g_allyChildObjs[i];
                if (e.objAddr == 0u || !e.isVexFireball)
                    continue;
                if (!ValidRdram(e.objAddr, 0x300u) || ReadU8(rdram, e.objAddr + 0x2f4u) != 0u)
                {
                    e = AllyChildEntry{};
                    RecountAllyChildren();
                }
            }
        }

        // Plays one of CJ's virtual custom MOTs (0xFF10..0xFF14 jump/slide, 0xFF20..0xFF2A weapon actions)
        bool PlayCjVirtualMot(uint8_t *rdram, void *ctx, void *runtime, uint32_t plAddr, uint16_t slotNo)
        {
            if (!rdram || !ctx || !runtime || !g_origPlayMotion || !ValidRdram(plAddr, 0x310u))
                return false;
            auto it = g_boundSlotMots.find(slotNo);
            if (it == g_boundSlotMots.end())
                return false;
            const uint32_t motAddr = it->second.motRdramAddr;
            if (!ValidRdram(motAddr, 32u) || std::memcmp(rdram + motAddr, "mtb3", 4) != 0)
                return false;
            CallGuestFn(g_origPlayMotion, kFnPlayMotion, rdram, ctx, runtime, plAddr, motAddr, 0u, 0u);
            return true;
        }

        // Applies authentic weapon/melee hit impact to a hostile enemy (HP drop, knockback, VFX, cash/wanted/RESPECT+)
        void ApplyCjHitToEnemy(uint8_t *rdram, void *ctx, void *runtime,
                               uint32_t plAddr, uint32_t emAddr,
                               int dmg, float knockback, bool bigSpark)
        {
            if (!ValidRdram(emAddr, 0x570u))
                return;
            const int16_t preHp = ReadI16(rdram, emAddr + 0x54au);
            if (preHp <= 0)
                return;
            const int16_t postHp = static_cast<int16_t>(std::max<int>(0, static_cast<int>(preHp) - dmg));
            WriteI16(rdram, emAddr + 0x54au, postHp);

            const uint32_t ep = ReadU32(rdram, emAddr + 0xf0u);
            const uint32_t pp = ReadU32(rdram, plAddr + 0xf0u);
            if (ValidRdram(ep, 12u))
            {
                const float ex = ReadF32(rdram, ep + 0u);
                const float ey = ReadF32(rdram, ep + 4u);
                const float ez = ReadF32(rdram, ep + 8u);
                SpawnFireVfxAt(rdram, ctx, runtime, ex, ey + 1.05f, ez, 0u,
                               bigSpark ? 0x40u : 0x4fu, bigSpark ? 0.88f : 0.56f);
                if (knockback > 0.01f && ValidRdram(pp, 12u))
                {
                    const float dx = ex - ReadF32(rdram, pp + 0u);
                    const float dz = ez - ReadF32(rdram, pp + 8u);
                    const float d = std::hypot(dx, dz);
                    if (d > 0.05f)
                    {
                        const float push = std::min(knockback, 1.85f);
                        WriteF32(rdram, ep + 0u, ex + (dx / d) * push);
                        WriteF32(rdram, ep + 8u, ez + (dz / d) * push);
                    }
                }
            }
            if (postHp <= 0)
            {
                g_cj.bonusCash += 100;
                g_cj.wantedStars = std::min(6, g_cj.wantedStars + 1);
                g_cj.lastCrimeMs = NowMonoMs();
                SetCjBanner(4, 1800); // RESPECT +
                SyncCjStateToRdram(rdram);
            }
        }

        // Fires CJ's currently equipped GTA SA weapon (0=Fists, 1=Bat, 2=Deagle, 3=Shotgun, 4=SMG, 5=AK-47, 6=RPG)
        void FireCjWeapon(uint8_t *rdram, void *ctx, void *runtime, uint32_t plAddr, int64_t now)
        {
            if (now < g_cj.nextFireAllowedMs || now < g_cj.reloadingUntilMs)
                return;
            if (!ValidRdram(plAddr, 0x1680u))
                return;
            const uint32_t plPosPtr = ReadU32(rdram, plAddr + 0xf0u);
            if (!ValidRdram(plPosPtr, 12u))
                return;

            const int wep = std::clamp(g_cj.weaponId.load(std::memory_order_relaxed), 0, kCjWeaponCount - 1);
            const float plX = ReadF32(rdram, plPosPtr + 0u);
            const float plY = ReadF32(rdram, plPosPtr + 4u);
            const float plZ = ReadF32(rdram, plPosPtr + 8u);
            const float plYaw = ReadF32(rdram, plAddr + 0x104u);

            // Auto-reload if firearm clip is empty
            if (wep >= 2 && g_cj.clipAmmo[wep] <= 0)
            {
                g_cj.reloadingUntilMs = now + (wep == 6 ? 1300 : 1050);
                PlayCjVirtualMot(rdram, ctx, runtime, plAddr, kSlotCjReload);
                PlaySummonerSe(rdram, ctx, runtime, 0x0014u);
                UpdateCjHudAtomics();
                return;
            }

            // Collect hostile enemies in front of CJ (or return locked aim target when GTA SA AIM is active!)
            const bool useAimLock = g_cj.aimActive.load(std::memory_order_relaxed) &&
                                    g_cj.hasLockedTarget &&
                                    wep >= 2 &&
                                    g_cj.lockedTargetEm != 0u &&
                                    ValidRdram(g_cj.lockedTargetEm, 0x620u) &&
                                    ((ReadU32(rdram, g_cj.lockedTargetEm + 0x250u) & 0x80000000u) == 0u) &&
                                    ReadI16(rdram, g_cj.lockedTargetEm + 0x54au) > 0;

            auto findClosestHostile = [&](float maxRange, float maxConeRad,
                                          float &outYaw, float &outPitch, float &outDist) -> uint32_t {
                if (useAimLock)
                {
                    const uint32_t lp = ReadU32(rdram, g_cj.lockedTargetEm + 0xf0u);
                    if (ValidRdram(lp, 12u))
                    {
                        const float ldx = ReadF32(rdram, lp + 0u) - plX;
                        const float ldy = (ReadF32(rdram, lp + 4u) + 1.05f) - (plY + 1.22f);
                        const float ldz = ReadF32(rdram, lp + 8u) - plZ;
                        const float ldist = std::hypot(ldx, ldz);
                        if (ldist <= std::max(maxRange, 28.0f))
                        {
                            outYaw = std::atan2(ldx, ldz);
                            outPitch = std::clamp(ldy / std::max(1.0f, ldist), -0.35f, 0.35f);
                            outDist = ldist;
                            return g_cj.lockedTargetEm;
                        }
                    }
                }
                uint32_t best = 0u;
                float bestD = maxRange;
                outYaw = plYaw;
                outPitch = 0.0f;
                outDist = maxRange;
                uint32_t node = ReadU32(rdram, kAddrEmManage + 0x500u);
                for (int g = 0; g < 128 && ValidRdram(node, 0x14u); ++g)
                {
                    const uint32_t cand = ReadU32(rdram, node + 0x08u);
                    node = ReadU32(rdram, node + 0x04u);
                    if (cand == 0u || !ValidRdram(cand, 0x620u))
                        continue;
                    if ((ReadU32(rdram, cand + 0x250u) & 0x80000000u) != 0u || ReadI16(rdram, cand + 0x54au) <= 0)
                        continue;
                    if (!IsHostileEnemyTarget(rdram, cand))
                        continue;
                    const uint32_t cp = ReadU32(rdram, cand + 0xf0u);
                    if (!ValidRdram(cp, 12u))
                        continue;
                    const float dx = ReadF32(rdram, cp + 0u) - plX;
                    const float dy = (ReadF32(rdram, cp + 4u) + 1.05f) - (plY + 1.22f);
                    const float dz = ReadF32(rdram, cp + 8u) - plZ;
                    const float dist = std::hypot(dx, dz);
                    if (dist < 0.25f || dist >= bestD)
                        continue;
                    const float ang = std::atan2(dx, dz);
                    float diff = ang - plYaw;
                    while (diff > 3.14159265f) diff -= 6.2831853f;
                    while (diff < -3.14159265f) diff += 6.2831853f;
                    if (std::fabs(diff) <= maxConeRad)
                    {
                        bestD = dist;
                        best = cand;
                        outYaw = ang;
                        outPitch = std::clamp(dy / std::max(1.5f, dist), -0.22f, 0.22f);
                        outDist = dist;
                    }
                }
                return best;
            };

            float aimYaw = plYaw, aimPitch = 0.0f, aimDist = 0.0f;
            g_cj.lastFireMs = now;

            if (wep == 0)
            {
                // 0: Fists — authentic GTA SA 6-hit street-fighting combo when tapping PUNCH/FIRE!
                if ((now - g_cj.nextFireAllowedMs) > 900)
                    g_cj.fistComboStep = 0;
                const int step = g_cj.fistComboStep % 6;
                g_cj.fistComboStep = (step + 1) % 6;
                g_cj.nextFireAllowedMs = now + (step == 5 ? 420 : 270);

                // Play CJ's staged GTA SA combo MOT directly!
                const BoundMoveSlot &bm = g_boundMoves[0][step];
                if (g_origPlayMotion && bm.valid && bm.usesNativeMot &&
                    ValidRdram(bm.motRdramAddr, 32u) &&
                    std::memcmp(rdram + bm.motRdramAddr, "mtb3", 4) == 0)
                {
                    CallGuestFn(g_origPlayMotion, kFnPlayMotion, rdram, ctx, runtime,
                                plAddr, bm.motRdramAddr, 0u, 0u);
                }
                const uint32_t target = findClosestHostile(2.6f, 1.20f, aimYaw, aimPitch, aimDist);
                PlaySummonerSe(rdram, ctx, runtime, (step >= 4) ? 0x0016u : 0x0018u);
                if (target != 0u)
                {
                    const int dmg = (step == 5) ? 52 : (step == 3 ? 38 : 28);
                    const float kb = (step == 5) ? 1.45f : (step == 3 ? 0.95f : 0.55f);
                    ApplyCjHitToEnemy(rdram, ctx, runtime, plAddr, target, dmg, kb, step >= 3);
                }
            }
            else if (wep == 1)
            {
                // 1: Baseball Bat — extended 3.0m reach + home-run knockback!
                g_cj.nextFireAllowedMs = now + 380;
                static constexpr uint16_t kBatSlots[3] = {kSlotCjBatSwing1, kSlotCjBatSwing2, kSlotCjBatSwing3};
                PlayCjVirtualMot(rdram, ctx, runtime, plAddr, kBatSlots[g_cj.batComboStep % 3]);
                g_cj.batComboStep = (g_cj.batComboStep + 1) % 3;
                PlaySummonerSe(rdram, ctx, runtime, 0x0019u);
                uint32_t node = ReadU32(rdram, kAddrEmManage + 0x500u);
                for (int g = 0; g < 128 && ValidRdram(node, 0x14u); ++g)
                {
                    const uint32_t cand = ReadU32(rdram, node + 0x08u);
                    node = ReadU32(rdram, node + 0x04u);
                    if (cand == 0u || !ValidRdram(cand, 0x620u) || !IsHostileEnemyTarget(rdram, cand))
                        continue;
                    if ((ReadU32(rdram, cand + 0x250u) & 0x80000000u) != 0u || ReadI16(rdram, cand + 0x54au) <= 0)
                        continue;
                    const uint32_t cp = ReadU32(rdram, cand + 0xf0u);
                    if (!ValidRdram(cp, 12u))
                        continue;
                    const float dx = ReadF32(rdram, cp + 0u) - plX;
                    const float dz = ReadF32(rdram, cp + 8u) - plZ;
                    const float dist = std::hypot(dx, dz);
                    if (dist > 3.0f)
                        continue;
                    float diff = std::atan2(dx, dz) - plYaw;
                    while (diff > 3.14159265f) diff -= 6.2831853f;
                    while (diff < -3.14159265f) diff += 6.2831853f;
                    if (std::fabs(diff) <= 1.25f)
                        ApplyCjHitToEnemy(rdram, ctx, runtime, plAddr, cand, 58, 1.65f, true);
                }
            }
            else if (wep == 2)
            {
                // 2: Desert Eagle — heavy semi-auto hand cannon (or close-range gun-butt!)
                const uint32_t closeEm = findClosestHostile(1.75f, 1.05f, aimYaw, aimPitch, aimDist);
                if (closeEm != 0u)
                {
                    g_cj.nextFireAllowedMs = now + 340;
                    PlayCjVirtualMot(rdram, ctx, runtime, plAddr, kSlotCjGunButt);
                    PlaySummonerSe(rdram, ctx, runtime, 0x0017u);
                    ApplyCjHitToEnemy(rdram, ctx, runtime, plAddr, closeEm, 45, 1.10f, false);
                }
                else
                {
                    g_cj.clipAmmo[2] = std::max(0, g_cj.clipAmmo[2] - 1);
                    g_cj.nextFireAllowedMs = now + 380;
                    g_cj.recoilAmount = 1.0f;
                    PlayCjVirtualMot(rdram, ctx, runtime, plAddr, kSlotCjPistolFire);
                    PlaySummonerSe(rdram, ctx, runtime, 0x0019u);
                    const uint32_t target = findClosestHostile(24.0f, 0.95f, aimYaw, aimPitch, aimDist);
                    const float mx = plX + std::sin(aimYaw) * 0.85f;
                    const float mz = plZ + std::cos(aimYaw) * 0.85f;
                    SpawnFireVfxAt(rdram, ctx, runtime, mx, plY + 1.28f, mz, 0u, 0x4fu, 0.65f);
                    if (target != 0u)
                        ApplyCjHitToEnemy(rdram, ctx, runtime, plAddr, target, 68, 0.95f, true);
                }
            }
            else if (wep == 3)
            {
                // 3: Pump Shotgun — devastating wide cone multi-pellet blast!
                g_cj.clipAmmo[3] = std::max(0, g_cj.clipAmmo[3] - 1);
                g_cj.nextFireAllowedMs = now + 820;
                g_cj.recoilAmount = 1.0f;
                PlayCjVirtualMot(rdram, ctx, runtime, plAddr, kSlotCjShotgunFire);
                PlaySummonerSe(rdram, ctx, runtime, 0x0019u);
                const float mx = plX + std::sin(plYaw) * 0.95f;
                const float mz = plZ + std::cos(plYaw) * 0.95f;
                SpawnFireVfxAt(rdram, ctx, runtime, mx, plY + 1.24f, mz, 0u, 0x40u, 0.95f);
                uint32_t node = ReadU32(rdram, kAddrEmManage + 0x500u);
                for (int g = 0; g < 128 && ValidRdram(node, 0x14u); ++g)
                {
                    const uint32_t cand = ReadU32(rdram, node + 0x08u);
                    node = ReadU32(rdram, node + 0x04u);
                    if (cand == 0u || !ValidRdram(cand, 0x620u) || !IsHostileEnemyTarget(rdram, cand))
                        continue;
                    if ((ReadU32(rdram, cand + 0x250u) & 0x80000000u) != 0u || ReadI16(rdram, cand + 0x54au) <= 0)
                        continue;
                    const uint32_t cp = ReadU32(rdram, cand + 0xf0u);
                    if (!ValidRdram(cp, 12u))
                        continue;
                    const float dx = ReadF32(rdram, cp + 0u) - plX;
                    const float dz = ReadF32(rdram, cp + 8u) - plZ;
                    const float dist = std::hypot(dx, dz);
                    if (dist > 13.5f)
                        continue;
                    float diff = std::atan2(dx, dz) - plYaw;
                    while (diff > 3.14159265f) diff -= 6.2831853f;
                    while (diff < -3.14159265f) diff += 6.2831853f;
                    if (std::fabs(diff) <= 0.52f)
                    {
                        const int dmg = static_cast<int>(std::clamp(90.0f - dist * 3.0f, 48.0f, 88.0f));
                        ApplyCjHitToEnemy(rdram, ctx, runtime, plAddr, cand, dmg, 1.75f, true);
                    }
                }
            }
            else if (wep == 4 || wep == 5)
            {
                // 4: Micro-SMG (rapid 105ms) / 5: AK-47 (heavy auto 145ms)
                const bool isAk = (wep == 5);
                g_cj.clipAmmo[wep] = std::max(0, g_cj.clipAmmo[wep] - 1);
                g_cj.nextFireAllowedMs = now + (isAk ? 145 : 105);
                g_cj.recoilAmount = isAk ? 0.68f : 0.45f;
                PlayCjVirtualMot(rdram, ctx, runtime, plAddr, isAk ? kSlotCjRifleFire : kSlotCjSmgFire);
                PlaySummonerSe(rdram, ctx, runtime, isAk ? 0x0017u : 0x0018u);
                const uint32_t target = findClosestHostile(isAk ? 26.0f : 19.0f, 0.85f, aimYaw, aimPitch, aimDist);
                const float mx = plX + std::sin(aimYaw) * 0.90f;
                const float mz = plZ + std::cos(aimYaw) * 0.90f;
                SpawnFireVfxAt(rdram, ctx, runtime, mx, plY + 1.26f, mz, 0u, 0x4fu, isAk ? 0.62f : 0.44f);
                if (target != 0u)
                    ApplyCjHitToEnemy(rdram, ctx, runtime, plAddr, target, isAk ? 32 : 18, isAk ? 0.35f : 0.18f, false);
            }
            else if (wep == 6)
            {
                // 6: RPG — real flying native PS2 rocket projectile (cOmbe 0x03be Subtype 0x13)!
                g_cj.clipAmmo[6] = 0;
                g_cj.nextFireAllowedMs = now + 900;
                g_cj.recoilAmount = 1.0f;
                PlayCjVirtualMot(rdram, ctx, runtime, plAddr, kSlotCjRpgFire);
                PlaySummonerSe(rdram, ctx, runtime, 0x0019u);
                findClosestHostile(30.0f, 1.05f, aimYaw, aimPitch, aimDist);
                const float mx = plX + std::sin(aimYaw) * 1.05f;
                const float mz = plZ + std::cos(aimYaw) * 1.05f;
                SpawnFireVfxAt(rdram, ctx, runtime, mx, plY + 1.38f, mz, 0u, 0x40u, 1.05f);
                SpawnOneVexFireball(rdram, ctx, runtime, plAddr, aimYaw, aimPitch, 110u, true);
                g_cj.wantedStars = std::min(6, g_cj.wantedStars + 1);
                g_cj.lastCrimeMs = now;
            }

            // Trigger smooth auto-reload immediately when clip hits 0
            if (wep >= 2 && g_cj.clipAmmo[wep] <= 0)
            {
                g_cj.reloadingUntilMs = now + (wep == 6 ? 1300 : 1050);
                if (wep != 6)
                    PlayCjVirtualMot(rdram, ctx, runtime, plAddr, kSlotCjReload);
            }
            SyncCjStateToRdram(rdram);
            UpdateCjHudAtomics();
        }

        // Per-frame GTA SA Locomotion (Run-to-Stop Skid Slide, Real Vertical Jump/Glide/Fall/Land),
        // Weapon Fire, Reload, Wanted Level, and Cash/HUD sync — runs ONLY when CharacterModel::Count is active!
        void StepCjPhysicsAndCombat(uint8_t *rdram, void *ctx, void *runtime,
                                    uint32_t plAddr, bool gameplayActive, int64_t now)
        {
            if (g_cj.needRestoreAfterLoad && gameplayActive)
                RestoreCjStateFromRdram(rdram);

            const int64_t dtMs = (g_cj.lastStepMs > 0) ? std::clamp<int64_t>(now - g_cj.lastStepMs, 8, 50) : 33;
            g_cj.lastStepMs = now;
            const float dtScale = static_cast<float>(dtMs) / 33.333f;

            // Smooth recoil decay
            if (g_cj.recoilAmount > 0.0f)
                g_cj.recoilAmount = std::max(0.0f, g_cj.recoilAmount - 0.14f * dtScale);

            // Reload completion
            if (g_cj.reloadingUntilMs > 0 && now >= g_cj.reloadingUntilMs)
            {
                g_cj.reloadingUntilMs = 0;
                const int w = std::clamp(g_cj.weaponId.load(std::memory_order_relaxed), 0, kCjWeaponCount - 1);
                if (w >= 2)
                    g_cj.clipAmmo[w] = kCjClipSizes[w];
                SyncCjStateToRdram(rdram);
            }

            // Wanted star cooldown decay (1 star every 22s out of combat)
            if (g_cj.wantedStars > 0 && (now - g_cj.lastCrimeMs) > 22000)
            {
                --g_cj.wantedStars;
                g_cj.lastCrimeMs = now;
                SyncCjStateToRdram(rdram);
            }

            if (!gameplayActive || !ValidRdram(plAddr, 0x1680u))
            {
                g_cj.prevPosValid = false;
                if (g_cj.jumpState != 0)
                {
                    g_cj.jumpState = 0;
                    g_cj.airOffsetY = 0.0f;
                    g_cj.velY = 0.0f;
                }
                g_cj.climbState = 0;
                g_cj.wallBlockFrames = 0;
                g_cj.slideActive = false;
                g_cj.hasLockedTarget = false;
                g_cj.curAimMotSlot = 0u;
                for (int i = 0; i < 5; ++i)
                    g_cj.aimState[i].store(0, std::memory_order_relaxed);
                UpdateCjHudAtomics();
                return;
            }

            // Sync live GTA SA Cash from God Hand gold + bonus payouts, and check WASTED state
            if (ValidRdram(kAddrCoreSave, 0x40u))
            {
                const int32_t gVal = static_cast<int32_t>(ReadU32(rdram, kAddrCoreSave + 0x0cu));
                if (gVal >= 0 && gVal < 10000000)
                    g_cj.cachedGold = gVal;
            }
            const int16_t plHp = ReadI16(rdram, plAddr + 0x54au);
            if (plHp <= 0)
            {
                g_cj.bannerId = 5; // WASTED
                g_cj.bannerUntilMs = now + 2000;
            }

            const uint32_t plPosPtr = ReadU32(rdram, plAddr + 0xf0u);
            if (!ValidRdram(plPosPtr, 12u))
            {
                UpdateCjHudAtomics();
                return;
            }

            float plX = ReadF32(rdram, plPosPtr + 0u);
            float plY = ReadF32(rdram, plPosPtr + 4u);
            float plZ = ReadF32(rdram, plPosPtr + 8u);
            float plYaw = ReadF32(rdram, plAddr + 0x104u);
            const uint8_t st2f4 = ReadU8(rdram, plAddr + 0x2f4u);
            const uint8_t st2f5 = ReadU8(rdram, plAddr + 0x2f5u);
            const uint8_t stickActive = ReadU8(rdram, plAddr + 0x61fu);
            const float stickAng = ReadF32(rdram, plAddr + 0x608u);

            // Abort jump/slide/climb cleanly if CJ is grabbed, hit-reacting, or dead
            const bool canLocomote = (st2f4 == 0u && st2f5 <= 0x06u && plHp > 0);
            if (!canLocomote && (g_cj.jumpState != 0 || g_cj.slideActive || g_cj.climbState != 0))
            {
                if (g_cj.jumpState >= 1 && g_cj.jumpState <= 3)
                    WriteF32(rdram, plPosPtr + 4u, g_cj.groundY);
                if (g_cj.climbState >= 1 && g_cj.climbState <= 4)
                    WriteF32(rdram, plPosPtr + 4u, g_cj.groundY);
                g_cj.jumpState = 0;
                g_cj.airOffsetY = 0.0f;
                g_cj.velY = 0.0f;
                g_cj.climbState = 0;
                g_cj.wallBlockFrames = 0;
                g_cj.slideActive = false;
            }

            // 0. GTA SA Building / Ledge Climbing State Machine (1=PULL, 2=STAND, 3=FINISH, 4=ON_LEDGE)!
            if (g_cj.climbState >= 1 && g_cj.climbState <= 3)
            {
                const int64_t elapsed = now - g_cj.climbStartMs;
                if (elapsed < 380)
                {
                    // Phase 1: CLIMB_Pull (0xFF15) — pull up vertically onto edge
                    const float u = std::clamp(static_cast<float>(elapsed) / 380.0f, 0.0f, 1.0f);
                    const float s = u * u * (3.0f - 2.0f * u);
                    plX = g_cj.climbStartX + g_cj.climbDirX * (0.35f * s);
                    plZ = g_cj.climbStartZ + g_cj.climbDirZ * (0.35f * s);
                    plY = g_cj.climbStartY + ((g_cj.ledgeHeight - 0.30f) - g_cj.climbStartY) * s;
                }
                else if (elapsed < 680)
                {
                    // Phase 2: CLIMB_Stand (0xFF16) — vault forward onto ledge top
                    if (g_cj.climbState < 2)
                    {
                        g_cj.climbState = 2;
                        PlayCjVirtualMot(rdram, ctx, runtime, plAddr, kSlotCjClimbStand);
                    }
                    const float u = std::clamp(static_cast<float>(elapsed - 380) / 300.0f, 0.0f, 1.0f);
                    const float s = u * u * (3.0f - 2.0f * u);
                    plX = (g_cj.climbStartX + g_cj.climbDirX * 0.35f) + (g_cj.ledgeTargetX - (g_cj.climbStartX + g_cj.climbDirX * 0.35f)) * s;
                    plZ = (g_cj.climbStartZ + g_cj.climbDirZ * 0.35f) + (g_cj.ledgeTargetZ - (g_cj.climbStartZ + g_cj.climbDirZ * 0.35f)) * s;
                    plY = (g_cj.ledgeHeight - 0.30f) + 0.30f * s;
                }
                else if (elapsed < 900)
                {
                    // Phase 3: CLIMB_Stand_finish (0xFF17) — stand upright on top of ledge
                    if (g_cj.climbState < 3)
                    {
                        g_cj.climbState = 3;
                        PlayCjVirtualMot(rdram, ctx, runtime, plAddr, kSlotCjClimbFinish);
                    }
                    plX = g_cj.ledgeTargetX;
                    plZ = g_cj.ledgeTargetZ;
                    plY = g_cj.ledgeHeight;
                }
                else
                {
                    // Phase 4: Standing cleanly on top of climbed ledge / building edge!
                    g_cj.climbState = 4;
                    plX = g_cj.ledgeTargetX;
                    plZ = g_cj.ledgeTargetZ;
                    plY = g_cj.ledgeHeight;
                    std::fprintf(stderr, "[char-mod] cj-climb: ON LEDGE pos=(%.2f,%.2f,%.2f)\n", plX, plY, plZ);
                    std::fflush(stderr);
                }
                WriteF32(rdram, plPosPtr + 0u, plX);
                WriteF32(rdram, plPosPtr + 4u, plY);
                WriteF32(rdram, plPosPtr + 8u, plZ);
                g_cj.prevPlX = plX;
                g_cj.prevPlY = plY;
                g_cj.prevPlZ = plZ;
                g_cj.prevPosValid = true;
                UpdateCjHudAtomics();
                return;
            }
            else if (g_cj.climbState == 4)
            {
                // Standing on climbed ledge: keep elevated Y until CJ walks/jumps off the ledge!
                const float dxL = plX - g_cj.ledgeTargetX;
                const float dzL = plZ - g_cj.ledgeTargetZ;
                const float distL = std::hypot(dxL, dzL);
                const float backDot = dxL * g_cj.climbDirX + dzL * g_cj.climbDirZ;
                if (distL > 2.65f || backDot < -0.55f)
                {
                    // Walked off the ledge -> smooth fall back down to street ground!
                    g_cj.climbState = 0;
                    g_cj.jumpState = 3; // FALL
                    g_cj.airOffsetY = std::max(0.10f, g_cj.ledgeHeight - g_cj.groundY);
                    g_cj.velY = -0.02f;
                    PlayCjVirtualMot(rdram, ctx, runtime, plAddr, kSlotCjFallFall);
                    std::fprintf(stderr, "[char-mod] cj-climb: DROP OFF LEDGE (airY=%.2f)\n", g_cj.airOffsetY);
                    std::fflush(stderr);
                }
                else
                {
                    plY = g_cj.ledgeHeight;
                    WriteF32(rdram, plPosPtr + 4u, plY);
                    g_cj.lastGroundedMs = now;
                }
            }

            // 1. Track horizontal velocity for authentic GTA SA Run-to-Stop Skid Slide + Stick telemetry!
            if (g_cj.prevPosValid)
            {
                const float dx = plX - g_cj.prevPlX;
                const float dz = plZ - g_cj.prevPlZ;
                const float vHoriz = std::hypot(dx, dz) / std::max(0.25f, dtScale);
                if (vHoriz < 2.0f) // Ignore teleports/room transitions
                {
                    if ((stickActive != 0u || vHoriz > 0.04f) && (now - g_cj.lastMoveLogMs) >= 600)
                    {
                        g_cj.lastMoveLogMs = now;
                        std::fprintf(stderr,
                                     "[char-mod] cj-move: stick=%u ang=%.2f st=%02x/%02x pos=(%.2f,%.2f,%.2f) v=%.3f\n",
                                     static_cast<unsigned>(stickActive), stickAng,
                                     static_cast<unsigned>(st2f4), static_cast<unsigned>(st2f5),
                                     plX, plY, plZ, vHoriz);
                        std::fflush(stderr);
                    }
                    if (g_cj.jumpState == 0 && !g_cj.slideActive && canLocomote)
                    {
                        g_cj.lastGroundedMs = now;
                        if (stickActive != 0u && vHoriz >= 0.125f)
                        {
                            g_cj.highSpeedAccumMs = std::min<int64_t>(1000, g_cj.highSpeedAccumMs + dtMs);
                            g_cj.lastRunSpeed = vHoriz;
                            const float inv = 1.0f / std::max(0.001f, std::hypot(dx, dz));
                            g_cj.runDirX = dx * inv;
                            g_cj.runDirZ = dz * inv;
                        }
                        else if (g_cj.highSpeedAccumMs >= 190 && (stickActive == 0u || vHoriz < 0.045f))
                        {
                            // Trigger GTA SA Run-to-Stop Skid Slide!
                            const float slideSpd = std::clamp(g_cj.lastRunSpeed * 0.85f, 0.11f, 0.24f);
                            g_cj.slideActive = true;
                            g_cj.slideVelX = g_cj.runDirX * slideSpd;
                            g_cj.slideVelZ = g_cj.runDirZ * slideSpd;
                            g_cj.slideStartMs = now;
                            g_cj.slideUntilMs = now + 340;
                            g_cj.highSpeedAccumMs = 0;
                            PlayCjVirtualMot(rdram, ctx, runtime, plAddr, kSlotCjRunStop);
                            SpawnFireVfxAt(rdram, ctx, runtime, plX, plY + 0.08f, plZ, 0u, 0x4fu, 0.30f);
                            if (g_cj.diagLogCount < 20u)
                            {
                                ++g_cj.diagLogCount;
                                std::fprintf(stderr, "[char-mod] cj-physics: RUN-STOP SLIDE triggered (spd=%.2f)\n", slideSpd);
                                std::fflush(stderr);
                            }
                        }
                        else if (vHoriz < 0.06f)
                        {
                            g_cj.highSpeedAccumMs = 0;
                        }
                    }
                }
            }

            // Step active Run-to-Stop Skid Slide deceleration
            if (g_cj.slideActive)
            {
                if (now >= g_cj.slideUntilMs || stickActive != 0u || !canLocomote)
                {
                    g_cj.slideActive = false;
                }
                else
                {
                    const float u = std::clamp(
                        static_cast<float>(g_cj.slideUntilMs - now) / 340.0f, 0.0f, 1.0f);
                    plX += g_cj.slideVelX * u * dtScale;
                    plZ += g_cj.slideVelZ * u * dtScale;
                    WriteF32(rdram, plPosPtr + 0u, plX);
                    WriteF32(rdram, plPosPtr + 8u, plZ);
                }
            }

            // 2. Real Vertical Jump, Air Arc, Wall-Contact Ledge Climb, Fall & Safe Ground-Clamped Land!
            const int64_t reqJumpMs = g_cj.pendingJumpMs.load(std::memory_order_acquire);
            if (reqJumpMs > 0)
            {
                const bool fresh = (now - reqJumpMs) <= 150;
                const bool canTakeoff = (g_cj.jumpState == 0 || g_cj.jumpState == 4 ||
                                         g_cj.climbState == 4 || (now - g_cj.lastGroundedMs) <= 100);
                if (fresh && canTakeoff && canLocomote)
                {
                    g_cj.pendingJumpMs.store(0, std::memory_order_release);
                    g_cj.slideActive = false;
                    g_cj.wallBlockFrames = 0;
                    if (g_cj.climbState == 4)
                    {
                        // Jumping OFF a climbed ledge!
                        g_cj.climbState = 0;
                        g_cj.airOffsetY = std::max(0.10f, g_cj.ledgeHeight - g_cj.groundY) + 0.06f;
                    }
                    else
                    {
                        g_cj.groundY = plY;
                        g_cj.airOffsetY = 0.06f;
                    }
                    g_cj.velY = 0.255f; // Crisp ~1.75m GTA SA jump arc!
                    g_cj.jumpState = 1; // LAUNCH
                    g_cj.jumpStartMs = now;
                    PlayCjVirtualMot(rdram, ctx, runtime, plAddr, kSlotCjJumpLaunch);
                    PlaySummonerSe(rdram, ctx, runtime, 0x0014u);
                    if (g_cj.diagLogCount < 20u)
                    {
                        ++g_cj.diagLogCount;
                        std::fprintf(stderr, "[char-mod] cj-physics: JUMP LAUNCH (groundY=%.2f)\n", g_cj.groundY);
                        std::fflush(stderr);
                    }
                }
                else if (!fresh)
                {
                    g_cj.pendingJumpMs.store(0, std::memory_order_release);
                }
            }

            if (g_cj.jumpState >= 1 && g_cj.jumpState <= 3)
            {
                // Detect horizontal wall/building blockage while jumping forward -> trigger GTA SA Ledge Climb!
                const float fwdX = std::sin(plYaw);
                const float fwdZ = std::cos(plYaw);
                if (g_cj.prevPosValid && g_cj.airOffsetY >= 0.30f && stickActive != 0u)
                {
                    const float actualFwd = (plX - g_cj.prevPlX) * fwdX + (plZ - g_cj.prevPlZ) * fwdZ;
                    if (actualFwd < 0.032f * dtScale)
                        ++g_cj.wallBlockFrames;
                    else
                        g_cj.wallBlockFrames = 0;

                    if (g_cj.wallBlockFrames >= 2)
                    {
                        // Grab the building edge / wall and climb up!
                        g_cj.wallBlockFrames = 0;
                        g_cj.jumpState = 0;
                        g_cj.velY = 0.0f;
                        g_cj.climbState = 1; // PULL
                        g_cj.climbStartMs = now;
                        g_cj.climbStartX = plX;
                        g_cj.climbStartY = g_cj.groundY + g_cj.airOffsetY;
                        g_cj.climbStartZ = plZ;
                        g_cj.climbDirX = fwdX;
                        g_cj.climbDirZ = fwdZ;
                        g_cj.ledgeHeight = g_cj.groundY + 2.15f;
                        g_cj.ledgeTargetX = plX + fwdX * 1.15f;
                        g_cj.ledgeTargetZ = plZ + fwdZ * 1.15f;
                        PlayCjVirtualMot(rdram, ctx, runtime, plAddr, kSlotCjClimbPull);
                        PlaySummonerSe(rdram, ctx, runtime, 0x0018u);
                        std::fprintf(stderr,
                                     "[char-mod] cj-climb: LEDGE GRAB triggered! start=(%.2f,%.2f,%.2f) -> ledge=(%.2f,%.2f,%.2f)\n",
                                     plX, g_cj.climbStartY, plZ, g_cj.ledgeTargetX, g_cj.ledgeHeight, g_cj.ledgeTargetZ);
                        std::fflush(stderr);
                        g_cj.prevPlX = plX;
                        g_cj.prevPlY = g_cj.climbStartY;
                        g_cj.prevPlZ = plZ;
                        g_cj.prevPosValid = true;
                        UpdateCjHudAtomics();
                        return;
                    }
                }
                else
                {
                    g_cj.wallBlockFrames = 0;
                }

                g_cj.airOffsetY += g_cj.velY * dtScale;
                g_cj.velY -= 0.0185f * dtScale;

                // Responsive airborne horizontal momentum when stick is pushed
                if (stickActive != 0u)
                {
                    plX += fwdX * 0.095f * dtScale;
                    plZ += fwdZ * 0.095f * dtScale;
                    WriteF32(rdram, plPosPtr + 0u, plX);
                    WriteF32(rdram, plPosPtr + 8u, plZ);
                }

                // Transition LAUNCH (1) -> GLIDE (2) -> FALL (3)
                if (g_cj.jumpState == 1 && (now - g_cj.jumpStartMs) >= 120)
                {
                    g_cj.jumpState = 2;
                    PlayCjVirtualMot(rdram, ctx, runtime, plAddr, kSlotCjJumpGlide);
                }
                else if (g_cj.jumpState == 2 && g_cj.velY < -0.02f)
                {
                    g_cj.jumpState = 3;
                    PlayCjVirtualMot(rdram, ctx, runtime, plAddr, kSlotCjFallFall);
                }

                // Safe ground collision clamp: CJ NEVER falls through the floor!
                if (g_cj.airOffsetY <= 0.0f && g_cj.velY <= 0.0f)
                {
                    g_cj.airOffsetY = 0.0f;
                    g_cj.velY = 0.0f;
                    g_cj.wallBlockFrames = 0;
                    g_cj.jumpState = 4; // LAND
                    g_cj.landUntilMs = now + 190;
                    WriteF32(rdram, plPosPtr + 4u, g_cj.groundY);
                    PlayCjVirtualMot(rdram, ctx, runtime, plAddr, kSlotCjJumpLand);
                    PlaySummonerSe(rdram, ctx, runtime, 0x0018u);
                }
                else
                {
                    const float clampedAir = std::clamp(g_cj.airOffsetY, 0.0f, 3.2f);
                    WriteF32(rdram, plPosPtr + 4u, g_cj.groundY + clampedAir);
                }
            }
            else if (g_cj.jumpState == 4 && now >= g_cj.landUntilMs)
            {
                g_cj.jumpState = 0;
            }

            // 2b. REAL GTA SA Gun Aiming, Target Lock-On, Auto-Turn & Projected Screen Reticle!
            const int curWep = std::clamp(g_cj.weaponId.load(std::memory_order_relaxed), 0, kCjWeaponCount - 1);
            const bool wantAim = g_cj.aimActive.load(std::memory_order_acquire) && (curWep >= 2) && (plHp > 0);
            if (!wantAim)
            {
                g_cj.lockedTargetEm = 0u;
                g_cj.hasLockedTarget = false;
                g_cj.curAimMotSlot = 0u;
                g_cj.pendingCycleTarget.store(false, std::memory_order_relaxed);
                g_cj.aimState[0].store(0, std::memory_order_relaxed);
                g_cj.aimState[1].store(0, std::memory_order_relaxed);
                g_cj.aimState[2].store(0, std::memory_order_relaxed);
                g_cj.aimState[3].store(500, std::memory_order_relaxed);
                g_cj.aimState[4].store(460, std::memory_order_release);
            }
            else
            {
                // Gather all live hostile enemies within 28m
                struct AimCand { uint32_t em; float dist; float yaw; float pitch; float score; int hpPct; };
                std::vector<AimCand> cands;
                cands.reserve(16);
                uint32_t node = ReadU32(rdram, kAddrEmManage + 0x500u);
                for (int g = 0; g < 128 && ValidRdram(node, 0x14u); ++g)
                {
                    const uint32_t em = ReadU32(rdram, node + 0x08u);
                    node = ReadU32(rdram, node + 0x04u);
                    if (em == 0u || !ValidRdram(em, 0x620u))
                        continue;
                    if ((ReadU32(rdram, em + 0x250u) & 0x80000000u) != 0u)
                        continue;
                    const int16_t hp = ReadI16(rdram, em + 0x54au);
                    if (hp <= 0 || !IsHostileEnemyTarget(rdram, em))
                        continue;
                    const uint32_t ep = ReadU32(rdram, em + 0xf0u);
                    if (!ValidRdram(ep, 12u))
                        continue;
                    const float dx = ReadF32(rdram, ep + 0u) - plX;
                    const float dy = (ReadF32(rdram, ep + 4u) + 1.10f) - (plY + 1.25f);
                    const float dz = ReadF32(rdram, ep + 8u) - plZ;
                    const float dist = std::hypot(dx, dz);
                    if (dist < 0.35f || dist > 28.0f)
                        continue;
                    const float tyaw = std::atan2(dx, dz);
                    float dyaw = tyaw - plYaw;
                    while (dyaw > 3.14159265f) dyaw -= 6.2831853f;
                    while (dyaw < -3.14159265f) dyaw += 6.2831853f;
                    const int16_t maxHp = std::max<int16_t>(1, ReadI16(rdram, em + 0x548u));
                    const int hpPct = std::clamp<int>((static_cast<int>(hp) * 100) / static_cast<int>(maxHp), 1, 100);
                    const float score = dist + std::fabs(dyaw) * 4.5f;
                    cands.push_back(AimCand{em, dist, tyaw, std::clamp(dy / std::max(1.0f, dist), -0.35f, 0.35f), score, hpPct});
                }

                const bool doCycle = g_cj.pendingCycleTarget.exchange(false, std::memory_order_acq_rel);
                int chosenIdx = -1;
                if (!cands.empty())
                {
                    if (g_cj.lockedTargetEm != 0u)
                    {
                        for (int i = 0; i < static_cast<int>(cands.size()); ++i)
                        {
                            if (cands[i].em == g_cj.lockedTargetEm)
                            {
                                chosenIdx = doCycle ? ((i + 1) % static_cast<int>(cands.size())) : i;
                                break;
                            }
                        }
                    }
                    if (chosenIdx < 0)
                    {
                        float bestSc = 1e9f;
                        for (int i = 0; i < static_cast<int>(cands.size()); ++i)
                        {
                            if (cands[i].score < bestSc)
                            {
                                bestSc = cands[i].score;
                                chosenIdx = i;
                            }
                        }
                    }
                }

                if (chosenIdx >= 0)
                {
                    const AimCand &t = cands[chosenIdx];
                    g_cj.lockedTargetEm = t.em;
                    g_cj.hasLockedTarget = true;
                    g_cj.lockedAimYaw = t.yaw;
                    g_cj.lockedAimPitch = t.pitch;

                    // Smoothly rotate CJ (pl+0x104) directly toward the locked enemy!
                    float dyaw = t.yaw - plYaw;
                    while (dyaw > 3.14159265f) dyaw -= 6.2831853f;
                    while (dyaw < -3.14159265f) dyaw += 6.2831853f;
                    plYaw += std::clamp(dyaw, -0.34f * dtScale, 0.34f * dtScale);
                    WriteF32(rdram, plAddr + 0x104u, plYaw);

                    // Project enemy 3D pos relative to CJ's facing/camera into [0..1000] screen coords!
                    float relYaw = t.yaw - plYaw;
                    while (relYaw > 3.14159265f) relYaw -= 6.2831853f;
                    while (relYaw < -3.14159265f) relYaw += 6.2831853f;
                    const int sx = std::clamp(500 + static_cast<int>(std::sin(relYaw) * 620.0f), 120, 880);
                    const int sy = std::clamp(465 - static_cast<int>(t.pitch * 520.0f) -
                                              static_cast<int>(std::clamp((t.dist - 5.0f) * 2.5f, -35.0f, 45.0f)),
                                              160, 760);

                    g_cj.aimState[0].store(1, std::memory_order_relaxed);
                    g_cj.aimState[1].store(1, std::memory_order_relaxed);
                    g_cj.aimState[2].store(t.hpPct, std::memory_order_relaxed);
                    g_cj.aimState[3].store(sx, std::memory_order_relaxed);
                    g_cj.aimState[4].store(sy, std::memory_order_release);

                    if ((now - g_cj.lastAimLogMs) >= 750)
                    {
                        g_cj.lastAimLogMs = now;
                        std::fprintf(stderr,
                                     "[char-mod] cj-aim LOCKED: em=0x%08x dist=%.1fm hp=%d%% scr=(%d,%d)\n",
                                     t.em, t.dist, t.hpPct, sx, sy);
                        std::fflush(stderr);
                    }
                }
                else
                {
                    // Free-aim crosshair (no hostile in 28m)
                    g_cj.lockedTargetEm = 0u;
                    g_cj.hasLockedTarget = false;
                    g_cj.aimState[0].store(1, std::memory_order_relaxed);
                    g_cj.aimState[1].store(0, std::memory_order_relaxed);
                    g_cj.aimState[2].store(0, std::memory_order_relaxed);
                    g_cj.aimState[3].store(500, std::memory_order_relaxed);
                    g_cj.aimState[4].store(460, std::memory_order_release);
                }

                // Transition-only Gun Aim / Strafe MOT playback (NEVER spam every frame!)
                if (g_cj.jumpState == 0 && g_cj.climbState == 0 &&
                    now >= g_cj.nextFireAllowedMs && now >= g_cj.reloadingUntilMs && st2f4 == 0u)
                {
                    uint16_t wantSlot = kSlotCjPistolAim;
                    if (stickActive != 0u)
                    {
                        if (stickAng < 0.78f)
                            wantSlot = kSlotCjGunFwd;
                        else if (stickAng > 2.35f)
                            wantSlot = kSlotCjGunBwd;
                        else
                            wantSlot = (stickAng < 1.57f) ? kSlotCjGunR : kSlotCjGunL;
                    }
                    if (wantSlot != g_cj.curAimMotSlot)
                    {
                        g_cj.curAimMotSlot = wantSlot;
                        if (!PlayCjVirtualMot(rdram, ctx, runtime, plAddr, wantSlot))
                            PlayCjVirtualMot(rdram, ctx, runtime, plAddr, kSlotCjPistolAim);
                    }
                }
                else
                {
                    g_cj.curAimMotSlot = 0u;
                }
            }

            // 3. Manual Reload & Weapon Fire (Fists, Bat, Deagle, Shotgun, SMG, AK-47, RPG)
            if (g_cj.pendingReload.exchange(false, std::memory_order_acq_rel))
            {
                const int w = std::clamp(g_cj.weaponId.load(std::memory_order_relaxed), 0, kCjWeaponCount - 1);
                if (w >= 2 && g_cj.clipAmmo[w] < kCjClipSizes[w] && now >= g_cj.reloadingUntilMs)
                {
                    g_cj.reloadingUntilMs = now + (w == 6 ? 1300 : 1050);
                    PlayCjVirtualMot(rdram, ctx, runtime, plAddr, kSlotCjReload);
                    PlaySummonerSe(rdram, ctx, runtime, 0x0014u);
                }
            }

            const bool tapFire = g_cj.pendingFireTap.exchange(false, std::memory_order_acq_rel);
            const bool heldFire = g_cj.fireHeld.load(std::memory_order_acquire);
            if ((tapFire || heldFire) && plHp > 0 && st2f4 == 0u)
            {
                g_cj.slideActive = false;
                FireCjWeapon(rdram, ctx, runtime, plAddr, now);
            }

            g_cj.prevPlX = plX;
            g_cj.prevPlY = plY;
            g_cj.prevPlZ = plZ;
            g_cj.prevPosValid = true;
            UpdateCjHudAtomics();
        }

        // ------------------------------------------------------------------
        // Hook 6: ComboObj_startNext_0x126918
        //   Binds each character's native/custom moveset for Square(x6),
        //   Neutral Tri/X, Down+Sq/Tri/X, AND Forward (Up)+Tri/X!
        // ------------------------------------------------------------------
        void HookComboStartNext(uint8_t *rdram, void *ctx, void *runtime)
        {
            const int desired = g_desiredModel.load(std::memory_order_acquire);
            const bool msOn = g_movesetEnabled.load(std::memory_order_acquire);
            const uint32_t pl = ReadCtxU32(ctx, kCtxA0);
            if (msOn && desired > 0 && ValidRdram(pl, 0x1680u) &&
                (!IsDlcPackageLiveFor(rdram, desired) || g_boundMovesModel != desired))
            {
                StageDlcPackage(rdram, ctx, runtime, ReadU32(rdram, pl + 0x304u), desired, false);
            }
            if (!msOn || desired <= 0 || g_boundMovesModel != desired || !g_origStartSkill)
            {
                g_origComboStartNext(rdram, ctx, runtime);
                return;
            }

            if (!ValidRdram(pl, 0x1680u))
            {
                g_origComboStartNext(rdram, ctx, runtime);
                return;
            }
            // Never hijack weapon swings (pl+0x698 = cOmWeapon*) or carried prop actions (pl+0x6a0 = cOmThrow*)!
            if (ValidRdram(ReadU32(rdram, pl + 0x698u), 0x100u) ||
                ValidRdram(ReadU32(rdram, pl + 0x6a0u), 0x100u))
            {
                g_origComboStartNext(rdram, ctx, runtime);
                return;
            }

            const bool isGodlyHandMan = (desired == static_cast<int>(CharacterModel::GodlyHandMan));
            const bool isSummoner = (desired == static_cast<int>(CharacterModel::Summoner));
            const bool isCj = (desired == (-1));
            const bool isSakugaDlc = (isGodlyHandMan || isSummoner || isCj);
            uint16_t comboId = ReadU16(rdram, pl + 0x5e2u);
            uint16_t step = ReadU16(rdram, pl + 0x5e0u);
            uint16_t maxSteps = (comboId == 0u) ? 6u : 1u;
            if (isGodlyHandMan && comboId == 0u && g_origGetComboMax)
            {
                // Query the player's REAL Square chain length (4 default, 5-6 if upgraded!)
                const uint32_t realMax = CallGuestFn(g_origGetComboMax, kFnGetComboMax,
                                                     rdram, ctx, runtime, kAddrCoreSave, 0u);
                if (realMax >= 1u && realMax <= 6u)
                    maxSteps = static_cast<uint16_t>(realMax);
            }
            if (comboId >= 6u || step >= maxSteps)
            {
                comboId = 0u;
                step = 0u;
                WriteU16(rdram, pl + 0x5e2u, 0u);
                WriteU16(rdram, pl + 0x5e0u, 0u);
            }

            // Detect Forward (Up) + Triangle (slot 6) & Forward (Up) + Cross (slot 7) while walking/standing!
            // (pl+0x61f != 0 means stick is actively pushed; pl+0x608 < 0.90 rad means pushed forward!)
            uint16_t lookupSlot = comboId;
            if ((comboId == 1u || comboId == 2u) && ReadU8(rdram, pl + 0x61fu) != 0u)
            {
                const float stickAng = ReadF32(rdram, pl + 0x608u);
                if (stickAng < 0.90f)
                {
                    const uint16_t fwdSlot = (comboId == 1u) ? 6u : 7u;
                    if (g_boundMoves[fwdSlot][0].valid)
                        lookupSlot = fwdSlot;
                }
            }

            const BoundMoveSlot &bm = g_boundMoves[lookupSlot][step];
            if (!bm.valid)
            {
                g_origComboStartNext(rdram, ctx, runtime);
                return;
            }

            // Replicate ComboObj_startNext_0x126918 exactly:
            WriteU16(rdram, pl + 0x5e4u, 0u);
            WriteU16(rdram, pl + 0x5e6u, 0u);
            uint32_t pwr = ReadU32(rdram, kAddrSkillPowerTbl + static_cast<uint32_t>(bm.baseSkillId) * 20u);
            if (isSummoner)
            {
                const int64_t nowMs = NowMonoMs();
                g_vexOpenPalmUntilMs = 0; // Close hands cleanly into solid fists on strikes!
                g_vexFistPunchUntilMs = nowMs + 640;

                // Mid-Combo 3D Demon Arm Transformation + Fire Launch Hit detection!
                //   - Neutral Tri (slot 1): Hellfire Demon-Fang Launcher L [Fire Launch] -> Left 3D Demon Arm + aimed Fireball!
                //   - Down + Sq   (slot 3): Twin-Fist Hell-Breaker [GUARD BREAK!] -> Right 3D Demon Arm + guard-shatter fire burst!
                const bool isFireLauncher = (lookupSlot == 0u && step == 3u) || lookupSlot == 1u || lookupSlot == 7u;
                const bool isDemonArmLeft = (lookupSlot == 0u && step == 2u) || lookupSlot == 1u;
                const bool isDemonArmRight = (lookupSlot == 0u && (step == 3u || step == 5u)) ||
                                             lookupSlot == 3u || lookupSlot == 4u || lookupSlot == 6u || lookupSlot == 7u;
                const bool isHeavy = (lookupSlot == 0u && step == 5u) || lookupSlot == 3u ||
                                     lookupSlot == 4u || lookupSlot == 6u || isFireLauncher;

                if (isDemonArmLeft || isDemonArmRight)
                {
                    const int64_t dur = (lookupSlot == 4u) ? 620 : (isHeavy ? 520 : 420);
                    TriggerDemonArmTransform(isDemonArmLeft ? 1 : 0, dur);
                    // Burst of hellfire sparks erupting around Vex's arm as it transforms!
                    const uint32_t pp = ReadU32(rdram, pl + 0xf0u);
                    if (ValidRdram(pp, 12u))
                    {
                        const float yaw = ReadF32(rdram, pl + 0x104u);
                        const float fx = ReadF32(rdram, pp + 0u) + std::sin(yaw) * 0.65f;
                        const float fy = ReadF32(rdram, pp + 4u) + 1.15f;
                        const float fz = ReadF32(rdram, pp + 8u) + std::cos(yaw) * 0.65f;
                        SpawnFireVfxAt(rdram, ctx, runtime, fx, fy, fz, 0u, isFireLauncher ? 0x40u : 0x4fu,
                                       isFireLauncher ? 0.90f : 0.78f);
                    }
                }
                if (isFireLauncher || (lookupSlot == 0u && step == 5u) || lookupSlot == 3u || lookupSlot == 4u || lookupSlot == 6u)
                {
                    g_vexFireHitUntilMs = nowMs + 780;
                    g_vexFireHitIsLauncher = isFireLauncher;
                }
                // Launch REAL flying PS2 Demon Fireballs out of Vex's transformed Demon Arm!
                //   - Neutral Triangle (slot 1, Fire Launch), Up+X (slot 7), Sq4 (slot 0, step 3): aimed Demon Fireball!
                //   - Down+Tri (slot 4, Charged Infernal Haymaker): 3-Way Demon Fireball Fan Spread!
                //   - Down+Sq (slot 3, Guard Breaker): pure overhead Guard-Shatter smash (no early fireball blocking the guard break!)
                if (lookupSlot == 4u)
                {
                    g_lastVexFireballQueueMs = nowMs;
                    QueueVexDemonFireball(3, 28u, true, 165);
                }
                else if (isFireLauncher && (lookupSlot != 1u || (nowMs - g_lastVexFireballQueueMs) >= 420))
                {
                    g_lastVexFireballQueueMs = nowMs;
                    QueueVexDemonFireball(1, (lookupSlot == 0u) ? 34u : 38u, false, 130);
                }
                pwr = ApplyVexSoulCrit(rdram, ctx, runtime, pwr, isHeavy);
            }
            WriteU32(rdram, pl + 0x1668u, pwr);
            WriteU32(rdram, pl + 0x166cu, pwr);

            // For GodlyHandMan & Vex: select exact 3-tier SEQ matching func_001269E0's pl+0x5f2 speed tier
            // (0..2 = Normal, 3 = Unleashed, else Raw) and zero $f12 start-frame skip!
            uint32_t chosenSeqAddr = bm.seqRdramAddr;
            if (isSakugaDlc)
            {
                const uint16_t tier5f2 = ReadU16(rdram, pl + 0x5f2u);
                if (tier5f2 == 3u && bm.seqUnleashedRdramAddr != 0u)
                    chosenSeqAddr = bm.seqUnleashedRdramAddr;
                else if (tier5f2 < 3u && bm.seqNormalRdramAddr != 0u)
                    chosenSeqAddr = bm.seqNormalRdramAddr;
            }

            if (bm.usesNativeMot &&
                ValidRdram(bm.motRdramAddr, 32u) && std::memcmp(rdram + bm.motRdramAddr, "mtb3", 4) == 0 &&
                ValidRdram(chosenSeqAddr, 32u) && std::memcmp(rdram + chosenSeqAddr, "SEQ\0", 4) == 0)
            {
                g_pendingNativeMotActive = true;
                g_pendingZeroStartFrame = isSakugaDlc;
                g_pendingNativeMotObj = pl;
                g_pendingNativeMotAddr = bm.motRdramAddr;
                g_pendingNativeSeqAddr = chosenSeqAddr;
            }
            else
            {
                g_pendingNativeMotActive = false;
                g_pendingZeroStartFrame = false;
            }

            CallGuestFn(g_origStartSkill, kFnStartSkill, rdram, ctx, runtime, pl, bm.baseSkillId, 0u);
            g_pendingNativeMotActive = false;
            g_pendingZeroStartFrame = false;

            WriteU16(rdram, pl + 0x5e0u, static_cast<uint16_t>(step + 1u));
            WriteCtxU32(ctx, kCtxV0, bm.baseSkillId);
            WriteCtxPc(ctx, ReadCtxU32(ctx, kCtxRa));

            if (g_moveLogCount < 40u)
            {
                ++g_moveLogCount;
                std::fprintf(stderr,
                             "[char-mod] move trigger: %s slot=(%u,%u) -> %s [%s, skill=%u, pwr=%u]\n",
                             CharacterModelName(static_cast<CharacterModel>(desired)),
                             lookupSlot, step, bm.label.c_str(),
                             bm.usesNativeMot ? "NATIVE-MOT" : "IN-GAME-FILL",
                             bm.baseSkillId, pwr);
                std::fflush(stderr);
            }
        }

        // ------------------------------------------------------------------
        // Hook 7: func_0010DE70_0x10de70 (state 0x0c — Running / Dash + Sq/Tri/X!)
        //   Binds every custom character's Dash+Square (slot 8), Dash+Triangle (slot 9),
        //   and Dash+Cross (slot 10) moves with custom animation, scaled damage & reactions!
        // ------------------------------------------------------------------
        void HookDashAttack(uint8_t *rdram, void *ctx, void *runtime)
        {
            const int desired = g_desiredModel.load(std::memory_order_acquire);
            const bool msOn = g_movesetEnabled.load(std::memory_order_acquire);
            const uint32_t pl = ReadCtxU32(ctx, kCtxA0);

            if (msOn && desired > 0 && ValidRdram(pl, 0x1690u) &&
                (!IsDlcPackageLiveFor(rdram, desired) || g_boundMovesModel != desired))
            {
                StageDlcPackage(rdram, ctx, runtime, ReadU32(rdram, pl + 0x304u), desired, false);
            }

            if (msOn && desired > 0 && g_boundMovesModel == desired && ValidRdram(pl, 0x1690u) &&
                ReadU8(rdram, pl + 0x2f6u) == 0u &&
                !ValidRdram(ReadU32(rdram, pl + 0x698u), 0x100u) &&
                !ValidRdram(ReadU32(rdram, pl + 0x6a0u), 0x100u))
            {
                const uint8_t sub = ReadU8(rdram, pl + 0x2f7u); // 0=Dash+Sq, 1=Dash+Tri, 2=Dash+X
                if (sub <= 2u)
                {
                    const BoundMoveSlot &bm = g_boundMoves[8u + sub][0];
                    const bool isSakugaDlc = (desired == static_cast<int>(CharacterModel::GodlyHandMan) ||
                                              desired == static_cast<int>(CharacterModel::Summoner) ||
                                              desired == (-1));
                    const bool isSummoner = (desired == static_cast<int>(CharacterModel::Summoner));
                    uint32_t dashSeqAddr = bm.seqRdramAddr;
                    if (isSakugaDlc)
                    {
                        const uint16_t tier5f2 = ReadU16(rdram, pl + 0x5f2u);
                        if (tier5f2 == 3u && bm.seqUnleashedRdramAddr != 0u)
                            dashSeqAddr = bm.seqUnleashedRdramAddr;
                        else if (tier5f2 < 3u && bm.seqNormalRdramAddr != 0u)
                            dashSeqAddr = bm.seqNormalRdramAddr;
                    }
                    if (bm.valid && bm.usesNativeMot &&
                        ValidRdram(bm.motRdramAddr, 32u) && std::memcmp(rdram + bm.motRdramAddr, "mtb3", 4) == 0 &&
                        ValidRdram(dashSeqAddr, 32u) && std::memcmp(rdram + dashSeqAddr, "SEQ\0", 4) == 0)
                    {
                        g_pendingNativeMotActive = true;
                        g_pendingZeroStartFrame = isSakugaDlc;
                        g_pendingNativeMotObj = pl;
                        g_pendingNativeMotAddr = bm.motRdramAddr;
                        g_pendingNativeSeqAddr = dashSeqAddr;

                        g_origDashAttack(rdram, ctx, runtime);
                        g_pendingNativeMotActive = false;
                        g_pendingZeroStartFrame = false;

                        // Apply character-specific Dash damage & reaction (launcher / guard-crush blowaway!)
                        const float atkMul = std::max(0.5f, ReadF32(rdram, pl + 0x600u));
                        const uint32_t basePwr = ReadU32(rdram, kAddrSkillPowerTbl + static_cast<uint32_t>(bm.baseSkillId) * 20u);
                        uint32_t scaledPwr = std::max<uint32_t>(10u, static_cast<uint32_t>(std::lround(basePwr * atkMul)));
                        if (isSummoner)
                        {
                            const int64_t nowMs = NowMonoMs();
                            g_vexOpenPalmUntilMs = 0;
                            g_vexFistPunchUntilMs = nowMs + 680;
                            if (sub == 1u)
                            {
                                TriggerDemonArmTransform(0, 560);
                                g_vexFireHitUntilMs = nowMs + 820;
                                g_vexFireHitIsLauncher = false;
                                QueueVexDemonFireball(1, 38u, false, 135);
                            }
                            scaledPwr = ApplyVexSoulCrit(rdram, ctx, runtime, scaledPwr, sub == 1u);
                        }
                        WriteU32(rdram, pl + 0x1668u, scaledPwr);
                        WriteU32(rdram, pl + 0x166cu, scaledPwr);
                        if (bm.baseSkillId == 39u || bm.baseSkillId == 49u)
                        {
                            // High Launcher reaction
                            WriteU32(rdram, pl + 0x1678u, 45u);
                            WriteU32(rdram, pl + 0x167cu, 45u);
                        }
                        else if (bm.baseSkillId == 60u || bm.baseSkillId == 68u)
                        {
                            // Guard-crushing Mega Blowaway reaction
                            WriteU32(rdram, pl + 0x1678u, 13u);
                            WriteU32(rdram, pl + 0x167cu, 13u);
                            WriteU16(rdram, pl + 0x1680u, 0x123u);
                            WriteU16(rdram, pl + 0x1682u, 0x123u);
                        }

                        if (g_moveLogCount < 40u)
                        {
                            ++g_moveLogCount;
                            static const char *const kBtn[3] = {"Sq", "Tri", "X"};
                            std::fprintf(stderr,
                                         "[char-mod] dash move trigger: %s Dash+%s -> %s [skill=%u, pwr=%u]\n",
                                         CharacterModelName(static_cast<CharacterModel>(desired)),
                                         kBtn[sub], bm.label.c_str(), bm.baseSkillId, scaledPwr);
                            std::fflush(stderr);
                        }
                        return;
                    }
                }
            }
            g_origDashAttack(rdram, ctx, runtime);
        }

        // ------------------------------------------------------------------
        // Hook 8: func_0010F720_0x10f720 (state 0x11 — Downed Enemy O Stomp!)
        //   Boosts Town Citizen's hilarious Riverdance Tantrum Stomp damage by 2.5x!
        // ------------------------------------------------------------------
        void HookStompState(uint8_t *rdram, void *ctx, void *runtime)
        {
            const int desired = g_desiredModel.load(std::memory_order_acquire);
            const bool msOn = g_movesetEnabled.load(std::memory_order_acquire);
            const uint32_t pl = ReadCtxU32(ctx, kCtxA0);
            const bool isCitizenInit = (msOn && desired == static_cast<int>(CharacterModel::TownCitizen) &&
                                        ValidRdram(pl, 0x1690u) && ReadU8(rdram, pl + 0x2f6u) == 0u);

            g_origStompState(rdram, ctx, runtime);

            if (isCitizenInit)
            {
                const uint32_t curDmg = ReadU32(rdram, pl + 0x1668u);
                const uint32_t boosted = std::max<uint32_t>(18u, (curDmg * 5u) / 2u);
                WriteU32(rdram, pl + 0x1668u, boosted);
                WriteU32(rdram, pl + 0x166cu, boosted);
            }
        }

        // ------------------------------------------------------------------
        // Hook 9: func_002A8578_0x2a8578 (Motion/SEQ starter)
        //   1) Substitutes (a1=motPtr, a2=seqPtr) for character combo/directional/dash attacks
        //   2) For Town Citizen (Moveset ON), hijacks Circle (O) stunned-enemy grabs/spanks,
        //      downed-enemy stomps, and open O kicks with time-synced custom gag animations
        //      while keeping origSeq + origFrames + origFlags untouched -> 0 softlocks ever!
        // ------------------------------------------------------------------
        void HookPlayMotion(uint8_t *rdram, void *ctx, void *runtime)
        {
            const uint32_t obj = ReadCtxU32(ctx, kCtxA0);
            if (g_getplayerOverrideObj != 0u && obj == g_getplayerOverrideObj)
            {
                // Safety validation when routing func_0023a300's paired grab animation onto a caught Allied Demon!
                const uint32_t motPtr = ReadCtxU32(ctx, kCtxA1);
                if (!ValidRdram(motPtr, 32u) || std::memcmp(rdram + motPtr, "mtb3", 4) != 0)
                {
                    static uint32_t s_pairRejectLog = 0u;
                    if (s_pairRejectLog < 12u)
                    {
                        ++s_pairRejectLog;
                        const uint32_t magic = ValidRdram(motPtr, 4u) ? ReadU32(rdram, motPtr) : 0u;
                        std::fprintf(stderr,
                                     "[char-mod] vex-brawl GRAB: paired mot rejected obj=0x%08x motPtr=0x%08x magic=0x%08x\n",
                                     obj, motPtr, magic);
                        std::fflush(stderr);
                    }
                    g_pairedMotPlayedOk = false;
                    WriteCtxPc(ctx, ReadCtxU32(ctx, kCtxRa));
                    return;
                }
                g_pairedMotPlayedOk = true;
                WriteCtxF32(ctx, kCtxF12, 0.0f); // Guarantee exact frame 0 sync with grabber!
                g_origPlayMotion(rdram, ctx, runtime);
                return;
            }
            if (g_allyHeldSuppressPlayMotion != 0u && obj == g_allyHeldSuppressPlayMotion)
            {
                WriteCtxPc(ctx, ReadCtxU32(ctx, kCtxRa));
                return;
            }
            if (g_pendingNativeMotActive)
            {
                if (obj == g_pendingNativeMotObj)
                {
                    WriteCtxU32(ctx, kCtxA1, g_pendingNativeMotAddr);
                    WriteCtxU32(ctx, kCtxA2, g_pendingNativeSeqAddr);
                    if (g_pendingZeroStartFrame)
                        WriteCtxF32(ctx, kCtxF12, 0.0f);
                    g_pendingNativeMotActive = false;
                    g_pendingZeroStartFrame = false;
                }
            }
            else if (const int curModel = g_desiredModel.load(std::memory_order_acquire);
                     curModel == static_cast<int>(CharacterModel::GodlyHandMan) ||
                     curModel == static_cast<int>(CharacterModel::Summoner) ||
                     curModel == (-1))
            {
                const bool isSummoner = (curModel == static_cast<int>(CharacterModel::Summoner));
                const bool isCj = (curModel == (-1));
                const uint32_t playerPtr = ReadU32(rdram, kAddrPlayerPtr);
                if (obj != 0u && obj == playerPtr)
                {
                    // Ensure DLC Partition is live (catches any PlayMotion firing before CalcParts after Quick Load)
                    if (!IsDlcPackageLiveFor(rdram, curModel) ||
                        g_boundMovesModel != curModel ||
                        g_boundSlotMots.empty())
                    {
                        const uint32_t datPtr = ValidRdram(obj, 0x310u) ? ReadU32(rdram, obj + 0x304u) : 0u;
                        StageDlcPackage(rdram, ctx, runtime, datPtr, curModel, false);
                    }
                    if (g_boundMovesModel == curModel && !g_boundSlotMots.empty())
                    {
                        const uint32_t origMot = ReadCtxU32(ctx, kCtxA1);
                        const uint8_t st2f4 = ValidRdram(obj, 0x300u) ? ReadU8(rdram, obj + 0x2f4u) : 0u;
                        const uint8_t st2f5 = ValidRdram(obj, 0x300u) ? ReadU8(rdram, obj + 0x2f5u) : 0u;
                        const uint8_t st2f6 = ValidRdram(obj, 0x300u) ? ReadU8(rdram, obj + 0x2f6u) : 0u;
                        bool matchedSlotOverride = false;

                        auto slotIt = g_pl00MotAddrToSlot.find(origMot);
                        if (slotIt != g_pl00MotAddrToSlot.end())
                        {
                            const uint16_t slotNo = slotIt->second;
                            auto ovIt = g_boundSlotMots.find(slotNo);
                            if (ovIt != g_boundSlotMots.end() &&
                                ValidRdram(ovIt->second.motRdramAddr, 32u) &&
                                std::memcmp(rdram + ovIt->second.motRdramAddr, "mtb3", 4) == 0)
                            {
                                const bool isRouletteOnly = (ovIt->second.flags == 2u);
                                const bool holdingWeaponOrProp =
                                    ValidRdram(obj, 0x6a8u) &&
                                    (ValidRdram(ReadU32(rdram, obj + 0x698u), 0x100u) ||
                                     ValidRdram(ReadU32(rdram, obj + 0x6a0u), 0x100u));
                                const bool skipForHeldItem =
                                    holdingWeaponOrProp && ((ovIt->second.flags & 1u) != 0u || st2f5 <= 2u);
                                if ((isRouletteOnly && (st2f5 < 0x18u || st2f5 > 0x2au)) || skipForHeldItem)
                                {
                                    // Leave non-Roulette callers & active weapon/box carry states on native Capcom MOT.
                                }
                                else
                                {
                                    matchedSlotOverride = true;
                                    WriteCtxU32(ctx, kCtxA1, ovIt->second.motRdramAddr);
                                    if ((ovIt->second.flags & 1u) == 0u)
                                        WriteCtxF32(ctx, kCtxF12, 0.0f);

                                    // Vex joyful gameplay synergies!
                                    if (isSummoner)
                                    {
                                        const int64_t now = NowMonoMs();
                                        // 1) Shadow-Phase Dodge near an enemy -> Arm PHANTOM COUNTER!
                                        if ((slotNo == 13u || slotNo == 15u || slotNo == 17u ||
                                             slotNo == 19u || slotNo == 158u || slotNo == 160u || slotNo == 162u) &&
                                            HasHostileEnemyNear(rdram, obj, 4.4f))
                                        {
                                            g_phantomCounterUntilMs = now + 1800;
                                            TriggerCapeSurge(0.36f);
                                            UpdateSummonHudStatus();
                                        }
                                        // 2) L2 Taunt Hype -> Cloak billow + open palms + shave 2.5s off Summon Cooldown!
                                        else if (slotNo == 139u || slotNo == 551u)
                                        {
                                            g_vexOpenPalmUntilMs = now + 1100;
                                            TriggerCapeSurge(0.34f);
                                            if (g_summonCooldownUntilMs > now)
                                                g_summonCooldownUntilMs = std::max(now, g_summonCooldownUntilMs - 2500);
                                            UpdateSummonHudStatus();
                                        }
                                        // 2b) Spank keeps open palm; Pummel/Finishers/Open-O/Stomps clench fists + Demon Arm on finishers!
                                        else if (slotNo == 511u || slotNo == 513u || slotNo == 515u)
                                        {
                                            g_vexOpenPalmUntilMs = now + 4500;
                                        }
                                        else if (slotNo == 422u || slotNo == 424u || slotNo == 426u ||
                                                 slotNo == 113u || slotNo == 104u || slotNo == 119u ||
                                                 slotNo == 121u || slotNo == 128u || slotNo == 555u ||
                                                 slotNo == 557u || slotNo == 565u || slotNo == 569u || slotNo == 596u)
                                        {
                                            g_vexOpenPalmUntilMs = 0;
                                            g_vexFistPunchUntilMs = now + 1400;
                                            if (slotNo == 426u || slotNo == 596u || slotNo == 104u)
                                            {
                                                TriggerDemonArmTransform(0, (slotNo == 426u) ? 760 : 680);
                                                g_vexFireHitUntilMs = now + 950;
                                                g_vexFireHitIsLauncher = (slotNo == 426u);
                                            }
                                        }
                                        // 3) R2 Demon-Lord Unleash -> Massive cape surge + summon Red Brute OR empower active allies!
                                        else if (slotNo == 3u)
                                        {
                                            g_vexOpenPalmUntilMs = now + 1500;
                                            TriggerCapeSurge(0.68f);
                                            if (g_allyDemonCount < kMaxAllyDemons)
                                            {
                                                g_queuedSummonKind = kDemonKindRed;
                                                g_queuedSummonFree = true;
                                            }
                                            else
                                            {
                                                for (int i = 0; i < g_allyDemonCount; ++i)
                                                {
                                                    g_allyDemons[i].expireMs = now + kAllyLifetimeMs;
                                                    const int16_t mx = ReadI16(rdram, g_allyDemons[i].objAddr + 0x548u);
                                                    if (mx > 0)
                                                        WriteI16(rdram, g_allyDemons[i].objAddr + 0x54au, mx);
                                                }
                                            }
                                        }
                                        // 4) Summoner Signature Roulettes -> Cloak billow + 3D Demon Arm + FREE bonus allied demon!
                                        else if (isRouletteOnly)
                                        {
                                            g_vexOpenPalmUntilMs = 0;
                                            g_vexFistPunchUntilMs = now + 1200;
                                            TriggerDemonArmTransform(0, 750);
                                            g_vexFireHitUntilMs = now + 1300;
                                            g_vexFireHitIsLauncher = true;
                                            QueueVexDemonFireball(3, 32u, true, 240);
                                            TriggerCapeSurge(0.56f);
                                            uint32_t bonusKind = 0u;
                                            if (slotNo == 27u || slotNo == 102u)
                                                bonusKind = kDemonKindGreen;
                                            else if (slotNo == 49u || slotNo == 130u || slotNo == 553u)
                                                bonusKind = kDemonKindPurple;
                                            else if (slotNo == 7u || slotNo == 386u || slotNo == 384u)
                                                bonusKind = kDemonKindRed;
                                            if (bonusKind != 0u)
                                            {
                                                g_queuedSummonKind = bonusKind;
                                                g_queuedSummonFree = true;
                                            }
                                        }
                                    }

                                    if (isCj)
                                    {
                                        if (slotNo == 3u)
                                            SetCjBanner(1, 2000); // GROVE STREET! on R2 Unleash
                                        else if (isRouletteOnly)
                                            SetCjBanner(2, 2200); // HESOYAM! on GTA SA Roulette
                                    }

                                    if (isRouletteOnly)
                                    {
                                        std::fprintf(stderr,
                                                     "[char-mod] %s roulette-mot: pl00[%u] -> %s (st=0x%02x, %u B)\n",
                                                     isCj ? "cj" : (isSummoner ? "vex" : "godly_hand_man"),
                                                     slotNo, ovIt->second.label.c_str(),
                                                     st2f5, ovIt->second.motSize);
                                        std::fflush(stderr);
                                    }
                                    else if (g_godly_hand_manSlotLogCount < 40u)
                                    {
                                        ++g_godly_hand_manSlotLogCount;
                                        std::fprintf(stderr,
                                                     "[char-mod] %s slot-mot: pl00[%u] -> %s (%u B, fl=%u)\n",
                                                     isCj ? "cj" : (isSummoner ? "vex" : "godly_hand_man"),
                                                     slotNo, ovIt->second.label.c_str(),
                                                     ovIt->second.motSize, ovIt->second.flags);
                                        std::fflush(stderr);
                                    }
                                }
                            }
                        }

                        // NOTE: cPl (st2f4 == 1, st2f5 in 8..37) is proven from SLUS_215.03 (0x129718) to be
                        // ENEMY-CATCHES-PLAYER (SetCatchedByEnemy), NOT player-grabs-enemy! Never replace
                        // Vex's being-caught/struggle motion with an attack animation (fixes grab misalignment!).
                        // Player-initiated Circle Pummel/Spank (2f4=0, 2f5=0x3b) & Finishers already use
                        // Vex's dedicated g_boundSlotMots (422/424/426, 511/513/515, 555..596) above.
                        (void)matchedSlotOverride;
                        (void)st2f4;
                        (void)st2f6;
                    }
                }
            }
            else if (g_movesetEnabled.load(std::memory_order_acquire) &&
                     g_desiredModel.load(std::memory_order_acquire) == static_cast<int>(CharacterModel::TownCitizen) &&
                     g_boundMovesModel == static_cast<int>(CharacterModel::TownCitizen) &&
                     g_boundCircleGagCount > 0 && g_circleStagingMotAddr[0] != 0u)
            {
                const uint32_t playerPtr = ReadU32(rdram, kAddrPlayerPtr);
                if (obj != 0u && obj == playerPtr && ValidRdram(obj, 0x1690u))
                {
                    const uint8_t st2f4 = ReadU8(rdram, obj + 0x2f4u);
                    const uint8_t st2f5 = ReadU8(rdram, obj + 0x2f5u);
                    const uint8_t st2f6 = ReadU8(rdram, obj + 0x2f6u);
                    const uint8_t st2f7 = ReadU8(rdram, obj + 0x2f7u);
                    const uint32_t origMot = ReadCtxU32(ctx, kCtxA1);

                    uint32_t chosenSrc = 0u;
                    uint32_t chosenSz = 0u;
                    const char *chosenLabel = nullptr;

                    if (st2f4 == 0u && st2f5 >= 0x38u && st2f5 <= 0x43u)
                    {
                        // Stunned enemy Circle (O) grab / pummel / spank / knee / suplex (ct=28..39 -> 2f4=0, 2f5=0x38..0x43)!
                        // (Never hijack 2f4=1, 2f5=8..37 which is ENEMY-catches-player!)
                        // Rotate gag on each fresh stunned Circle entry (st2f6 == 0 or new st2f5)
                        if (st2f6 == 0u || st2f5 != g_lastCircleState2f5)
                        {
                            ++g_citizenCircleCycle;
                            g_lastCircleState2f5 = st2f5;
                        }
                        int stunnedIndices[kMaxBoundCircleGags];
                        int stunnedCnt = 0;
                        for (int i = 0; i < g_boundCircleGagCount; ++i)
                        {
                            if (g_boundCircleGags[i].valid && g_boundCircleGags[i].kind == 0u)
                                stunnedIndices[stunnedCnt++] = i;
                        }
                        if (stunnedCnt > 0)
                        {
                            const auto &g = g_boundCircleGags[stunnedIndices[g_citizenCircleCycle % stunnedCnt]];
                            chosenSrc = g.motRdramAddr;
                            chosenSz = g.motSize;
                            chosenLabel = g.label.c_str();
                        }
                    }
                    else if (st2f4 == 0u && st2f5 == 0x11u)
                    {
                        // Downed enemy Circle (O) Stomp: sub 0/2 = Riverdance Tantrum, sub 4 = Starfish Butt-Slam!
                        const uint8_t wantKind = (st2f6 >= 4u) ? 2u : 1u;
                        for (int i = 0; i < g_boundCircleGagCount; ++i)
                        {
                            if (g_boundCircleGags[i].valid && g_boundCircleGags[i].kind == wantKind)
                            {
                                chosenSrc = g_boundCircleGags[i].motRdramAddr;
                                chosenSz = g_boundCircleGags[i].motSize;
                                chosenLabel = g_boundCircleGags[i].label.c_str();
                                break;
                            }
                        }
                    }
                    else if (st2f4 == 0u && st2f5 == 0x10u)
                    {
                        // Open Circle (O) kick: neutral O = Spinning Panic Flurry (slot 7, 50f),
                        // Down+O = Desperate Panic Floor-Slide Sweep (slot 5, 58f) — matches low-kick hitbox!
                        const uint16_t kickSlot = (st2f7 == 0u) ? 7u : 5u;
                        const BoundMoveSlot &kb = g_boundMoves[kickSlot][0];
                        if (kb.valid && kb.usesNativeMot && kb.motSize >= 32u && kb.motSize <= kCircleStagingSize)
                        {
                            chosenSrc = kb.motRdramAddr;
                            chosenSz = kb.motSize;
                            chosenLabel = kb.label.c_str();
                        }
                    }

                    if (chosenSrc != 0u && chosenSz >= 32u && chosenSz <= kCircleStagingSize)
                    {
                        const uint32_t staged = StageCircleMot(rdram, chosenSrc, chosenSz, origMot);
                        if (staged != 0u)
                        {
                            WriteCtxU32(ctx, kCtxA1, staged);
                            if (g_circleLogCount < 40u)
                            {
                                ++g_circleLogCount;
                                std::fprintf(stderr,
                                             "[char-mod] circle-gag: Town Citizen -> %s "
                                             "(2f4=%u 2f5=0x%02x 2f6=%u gagFr=%u origFl=%u)\n",
                                             chosenLabel ? chosenLabel : "Gag",
                                             st2f4, st2f5, st2f6,
                                             ReadU16(rdram, staged + 4u),
                                             ReadU8(rdram, origMot + 7u));
                                std::fflush(stderr);
                            }
                        }
                    }
                }
            }
            g_origPlayMotion(rdram, ctx, runtime);
        }

        // ------------------------------------------------------------------
        // Hook 10: cMessage_getMessageAddr_0x2aead0 (Bank 3 Roulette Move Text!)
        //   When GodlyHandMan is selected, redirects Bank 3 Roulette Move Names
        //   [0x30d1..0x30ef] (used by Pause Menu -> God Reel, Skill Shop, and
        //   Acquired Scroll banners) to GodlyHandMan's native 16-bit GHM glyph streams.
        //   Also keeps core_usa.bin[0..30] R1 Wheel TIM2s synchronized on menus!
        // ------------------------------------------------------------------
        void HookGetMessageAddr(uint8_t *rdram, void *ctx, void *runtime)
        {
            const int desired = g_desiredModel.load(std::memory_order_acquire);
            const bool hasCustomRoulette = (desired == static_cast<int>(CharacterModel::GodlyHandMan) ||
                                            desired == static_cast<int>(CharacterModel::Summoner) ||
                                            desired == (-1));
            SyncCustomRouletteTextures(rdram, desired);

            if (hasCustomRoulette)
            {
                const uint16_t msgId = static_cast<uint16_t>(ReadCtxU32(ctx, kCtxA1) & 0xffffu);
                if (msgId >= kRouletteMsgIdFirst && msgId <= kRouletteMsgIdLast)
                {
                    if (!IsDlcPackageLiveFor(rdram, desired) ||
                        g_rouletteTextBase == 0u ||
                        g_customRouletteMsgModel != desired)
                    {
                        const uint32_t pl = ReadU32(rdram, kAddrPlayerPtr);
                        const uint32_t datPtr = ValidRdram(pl, 0x310u) ? ReadU32(rdram, pl + 0x304u) : 0u;
                        StageDlcPackage(rdram, ctx, runtime, datPtr, desired, false);
                    }
                    const uint32_t reelId = static_cast<uint32_t>(msgId - kRouletteMsgIdFirst);
                    const uint32_t addr = g_customRouletteMsgAddr[reelId];
                    if (addr != 0u && ValidRdram(addr, 4u))
                    {
                        if (g_rouletteTextLogCount < 20u)
                        {
                            ++g_rouletteTextLogCount;
                            std::fprintf(stderr,
                                         "[char-mod] %s roulette msg: 0x%04x (reel=%u) -> 0x%08x\n",
                                         desired == static_cast<int>(CharacterModel::Summoner) ? "vex" : "godly_hand_man",
                                         msgId, reelId, addr);
                            std::fflush(stderr);
                        }
                        WriteCtxU32(ctx, kCtxV0, addr);
                        WriteCtxPc(ctx, ReadCtxU32(ctx, kCtxRa));
                        return;
                    }
                }
            }
            g_origGetMessageAddr(rdram, ctx, runtime);
        }

        // Safely sanitizes cSnd's active cSndBgmNode linked list (0x005fee18, 16-slot pool, 0xdc stride):
        //   1. Purges duplicate (bgmDataId, trackNo) zombie nodes (e.g. 15 leaked trackNo=1 Demon BGM nodes
        //      that otherwise play sequentially for ~15s when a cutscene calls cSnd_BgmFadeOutAll!).
        //   2. On cSnd_BgmFadeOutAll(cSnd, bankId, exceptTrack, fadeSec), immediately releases matching nodes
        //      whose CRI ADX stream has not even started (node+0x48 == 0, verified from func_00373A50 &
        //      UpdateSequenceNode_373430) instead of letting FadeOut start them just to fade them out!
        void SanitizeSndBgmNodeList(uint8_t *rdram, void *ctx, void *runtime,
                                    const char *reason, bool fadeFilter,
                                    int32_t fadeBankId, int32_t fadeExceptTrack)
        {
            if (!rdram || !ctx || !runtime || !g_fnSndBgmNodeRelease || g_inSndBgmSanitize > 0)
                return;
            const uint32_t head = ReadU32(rdram, kAddrSnd + 0x18u);
            if (head == 0u || !ValidRdram(head, 0xdcu))
                return;

            struct ScopedSanitizeGuard
            {
                ScopedSanitizeGuard() { ++g_inSndBgmSanitize; }
                ~ScopedSanitizeGuard() { --g_inSndBgmSanitize; }
            } sanitizeGuard;

            struct BgmNodeInfo
            {
                uint32_t addr = 0u;
                int32_t bank = 0;
                int32_t track = 0;
                int32_t state = 0;
                uint32_t flags = 0u;
                uint32_t substate = 0u;
                uint32_t adxState = 0u;
                uint32_t adxFade = 0u;
                bool release = false;
            };

            BgmNodeInfo nodes[16];
            int count = 0;
            uint32_t cur = head;
            while (cur != 0u && count < 16 && ValidRdram(cur, 0xdcu))
            {
                bool seen = false;
                for (int i = 0; i < count; ++i)
                {
                    if (nodes[i].addr == cur)
                    {
                        seen = true;
                        break;
                    }
                }
                if (seen)
                    break;

                const int32_t st = ReadI32(rdram, cur + 0x94u);
                const uint32_t next = ReadU32(rdram, cur + 0x88u);
                if (st != 0)
                {
                    BgmNodeInfo &n = nodes[count++];
                    n.addr = cur;
                    n.bank = ReadI32(rdram, cur + 0x8cu);
                    n.track = ReadI32(rdram, cur + 0x90u);
                    n.state = st;
                    n.flags = ReadU32(rdram, cur + 0x98u);
                    n.substate = ReadU32(rdram, cur + 0xb0u);
                    n.adxState = ReadU32(rdram, cur + 0x48u);
                    n.adxFade = ReadU32(rdram, cur + 0x4cu);
                }
                cur = next;
            }
            if (count <= 0)
                return;

            // Rule 1: Deduplicate any repeated (bank, track) entries
            for (int i = 0; i < count; ++i)
            {
                bool firstOfPair = true;
                for (int p = 0; p < i; ++p)
                {
                    if (nodes[p].bank == nodes[i].bank && nodes[p].track == nodes[i].track)
                    {
                        firstOfPair = false;
                        break;
                    }
                }
                if (!firstOfPair)
                    continue;

                int dupCount = 0;
                int bestIdx = -1;
                int bestScore = -1;
                bool groupHasAdx = false;
                for (int j = i; j < count; ++j)
                {
                    if (nodes[j].bank == nodes[i].bank && nodes[j].track == nodes[i].track)
                    {
                        ++dupCount;
                        if (nodes[j].adxState != 0u)
                            groupHasAdx = true;
                        const int score = (nodes[j].adxState != 0u ? 4 : 0) +
                                          (nodes[j].adxFade != 0u ? 2 : 0) +
                                          (nodes[j].substate != 0u ? 1 : 0);
                        if (score > bestScore)
                        {
                            bestScore = score;
                            bestIdx = j;
                        }
                    }
                }
                if (dupCount < 2)
                    continue;

                bool otherHasAdx = false;
                for (int j = 0; j < count; ++j)
                {
                    if ((nodes[j].bank != nodes[i].bank || nodes[j].track != nodes[i].track) &&
                        nodes[j].adxState != 0u)
                    {
                        otherHasAdx = true;
                        break;
                    }
                }
                const bool matchesFade = fadeFilter &&
                                         (nodes[i].bank == fadeBankId) &&
                                         (nodes[i].track != fadeExceptTrack);
                const bool dropEntireGroup = (!groupHasAdx) && (otherHasAdx || matchesFade);
                for (int j = i; j < count; ++j)
                {
                    if (nodes[j].bank == nodes[i].bank && nodes[j].track == nodes[i].track)
                    {
                        if (dropEntireGroup || j != bestIdx)
                            nodes[j].release = true;
                    }
                }
            }

            // Rule 2: On FadeOutAll, immediately release matching nodes that have not even started ADX playback
            if (fadeFilter)
            {
                for (int i = 0; i < count; ++i)
                {
                    if (!nodes[i].release &&
                        nodes[i].bank == fadeBankId &&
                        nodes[i].track != fadeExceptTrack &&
                        nodes[i].adxState == 0u)
                    {
                        nodes[i].release = true;
                    }
                }
            }

            int released = 0;
            for (int i = 0; i < count; ++i)
            {
                if (!nodes[i].release)
                    continue;
                CallGuestFn(g_fnSndBgmNodeRelease, kFnSndBgmNodeRelease,
                            rdram, ctx, runtime, nodes[i].addr);
                ++released;
            }

            if (released > 0 && g_bgmSanitizeLogCount < 32u)
            {
                ++g_bgmSanitizeLogCount;
                std::fprintf(stderr,
                             "[char-mod] bgm-sanitize(%s): total=%d released=%d (fade=%d bank=%d except=%d)",
                             reason ? reason : "?", count, released,
                             fadeFilter ? 1 : 0, fadeBankId, fadeExceptTrack);
                for (int i = 0; i < count; ++i)
                {
                    std::fprintf(stderr, " [%d:b%d/t%d st=%d sub=%u adx=%u/%u%s]",
                                 i, nodes[i].bank, nodes[i].track, nodes[i].state,
                                 nodes[i].substate, nodes[i].adxState, nodes[i].adxFade,
                                 nodes[i].release ? "->REL" : "->KEEP");
                }
                std::fprintf(stderr, "\n");
                std::fflush(stderr);
            }
        }

        // ------------------------------------------------------------------
        // Hooks 11..22: Vex (Demon Summoner) Allied Demon Summoning Engine
        //   - HookEmManageMain: per-frame async em20.dat preload, spawn/dismiss
        //     processing, 45s expiry, death pruning, and distance leash!
        //   - HookEm00Move + HookGetplayer: Shadow-Target cPl proxy redirection
        //     so Allied Demons hunt hostile enemies & flank-escort Vex!
        //   - HookCreateDamageGive / Take: team 2 -> 0 faction flip so allies
        //     shred enemies and NEVER hurt Vex (and Vex never hurts allies)!
        //   - HookGetTargetNear / HookIsEnemyAlive / HookCkEnemyActiveNear:
        //     hide allies from auto-aim, music & room-clear checks!
        //   - HookEmManageReleaseAll / HookEmSetParamRoomInit: room-change cleanup!
        //   - HookEm00HitReaction: focus-fire Vex's current hit target!
        //   - HookSetPlCatched: prevent Ally Demon from ever triggering player grab!
        // ------------------------------------------------------------------
        void HookEmManageMain(uint8_t *rdram, void *ctx, void *runtime)
        {
            // Detect Quick Load FIRST before restoring/mutating cEmManage or ally timers!
            CheckAndHandleSaveStateLoad(rdram);
            // Always restore persistently-hidden Allied Demons BEFORE cEmManage_Main ticks AI/deaths/spawns!
            RestoreAlliesToEmList(rdram);

            // 0. Heal any leaked/duplicate cSndBgmNode entries on Quick Load or O(1) duplicate detection
            if (g_needSanitizeHeapsAfterLoad)
            {
                g_needSanitizeHeapsAfterLoad = false;
                if (g_origHeapFreeHook)
                {
                    auto isTm3InUseByLiveActor = [&](uint32_t ptr) -> bool {
                        if (ptr == 0u || !ValidRdram(kAddrEmManage, 0x510u))
                            return false;
                        uint32_t node = ReadU32(rdram, kAddrEmManage + 0x500u);
                        for (int guard = 0; guard < 128 && ValidRdram(node, 0x14u); ++guard)
                        {
                            const uint32_t em = ReadU32(rdram, node + 0x08u);
                            if (em != 0u && ValidRdram(em, 0x290u) && ReadU32(rdram, em + 0x284u) == ptr)
                                return true;
                            node = ReadU32(rdram, node + 0x04u);
                        }
                        const uint32_t pl = ReadU32(rdram, kAddrPlayerPtr);
                        if (ValidRdram(pl, 0x290u) && ReadU32(rdram, pl + 0x284u) == ptr)
                            return true;
                        return false;
                    };

                    auto purgeLeakedTm3sInHeap = [&](uint32_t heapStruct, const char *label) {
                        if (!ValidRdram(heapStruct, 16u))
                            return;
                        std::vector<uint32_t> leaked;
                        const uint32_t head = ReadU32(rdram, heapStruct);
                        if (ValidRdram(head, 0x20u))
                        {
                            uint32_t node = ReadU32(rdram, head + 0x08u);
                            for (uint32_t i = 0; i < 4096u && ValidRdram(node, 0x20u); ++i)
                            {
                                const uint32_t next = ReadU32(rdram, node + 0x08u);
                                const uint32_t bsz = ReadU32(rdram, node + 0x10u);
                                const uint32_t userPtr = node + 0x20u;
                                if (bsz >= 0x4000u && bsz <= 0x30000u &&
                                    ValidRdram(userPtr, 4u) &&
                                    std::memcmp(rdram + userPtr, "TM3\0", 4) == 0 &&
                                    !isTm3InUseByLiveActor(userPtr))
                                {
                                    leaked.push_back(userPtr);
                                }
                                if (next == 0u || next == node)
                                    break;
                                node = next;
                            }
                        }
                        uint32_t freedCnt = 0u;
                        for (uint32_t p : leaked)
                        {
                            if (IsBlockLiveInHeap(rdram, heapStruct, p))
                            {
                                CallGuestFn(g_origHeapFreeHook, kFnHeapFree, rdram, ctx, runtime, heapStruct, p);
                                if (ValidRdram(p - 0x20u, 0x10u))
                                {
                                    WriteU32(rdram, p - 0x20u + 0x04u, 0u);
                                    WriteU32(rdram, p - 0x20u + 0x08u, 0u);
                                }
                                ++freedCnt;
                            }
                        }
                        SanitizeAndRepairHeap(rdram, heapStruct, label);
                        if (freedCnt > 0u)
                        {
                            uint32_t hn = 0, hm = 0, ht = 0;
                            InspectHeapFree(rdram, heapStruct, hn, hm, ht);
                            std::fprintf(stderr,
                                         "[char-mod] save-load heap self-heal (%s): freed %u leaked TM3 block(s) -> maxFree=%u B (tot=%u B)\n",
                                         label, freedCnt, hm, ht);
                            std::fflush(stderr);
                        }
                    };

                    // Heap 1 (0x00754210) is sound/CRI-ADX only — native God Hand NEVER stores TM3 textures there!
                    purgeLeakedTm3sInHeap(0x00754210u, "heap1-sound");
                    // Heap 3 (0x00754230) is Pause/Subscreen UI only — purge orphan TM3s whenever no subscreen is open!
                    if ((ReadU32(rdram, 0x00747a78u) & 0x40000000u) == 0u)
                        purgeLeakedTm3sInHeap(0x00754230u, "heap3-subscr");
                    else
                        SanitizeAndRepairHeap(rdram, 0x00754230u, "heap3-subscr");
                }
            }
            if (g_needSanitizeBgmAfterLoad)
            {
                g_needSanitizeBgmAfterLoad = false;
                SanitizeSndBgmNodeList(rdram, ctx, runtime, "save-load", false, -1, -1);
            }
            else if (g_fnSndBgmNodeRelease)
            {
                const uint32_t n0 = ReadU32(rdram, kAddrSnd + 0x18u);
                if (n0 != 0u && ValidRdram(n0, 0xdcu))
                {
                    const uint32_t n1 = ReadU32(rdram, n0 + 0x88u);
                    if (n1 != 0u && ValidRdram(n1, 0xdcu))
                    {
                        const uint32_t n2 = ReadU32(rdram, n1 + 0x88u);
                        const bool samePair = (ReadI32(rdram, n0 + 0x8cu) == ReadI32(rdram, n1 + 0x8cu)) &&
                                              (ReadI32(rdram, n0 + 0x90u) == ReadI32(rdram, n1 + 0x90u));
                        if (n2 != 0u || samePair)
                            SanitizeSndBgmNodeList(rdram, ctx, runtime, "dup-guard", false, -1, -1);
                    }
                }
            }

            // Prune any dying-ally addresses that have already been removed from cEmManage
            for (uint32_t &a : g_dyingAllyAddrs)
            {
                if (a != 0u && !IsEmInManageList(rdram, a))
                    a = 0u;
            }

            const int desired = g_desiredModel.load(std::memory_order_acquire);
            const bool isVex = (desired == static_cast<int>(CharacterModel::Summoner));
            const uint32_t plAddr = ReadU32(rdram, kAddrPlayerPtr);
            const bool inCutscene = (ReadU32(rdram, 0x00747a84u) & 0x20000000u) != 0u;
            const bool gameplayActive = !inCutscene && ValidRdram(plAddr, 0x1680u) &&
                                        ((ReadU32(rdram, 0x00747a78u) & 0x40000000u) == 0u);

            // Auto-heal stale cutscene actors if a cutscene exited without firing HookEventEndPlay/HookModelDestroy,
            // so HasSwappedCutsceneActor() can NEVER silently block Allied Demon summoning until Quick Load!
            static uint32_t s_nonCutsceneGameplayFrames = 0u;
            if (gameplayActive && !inCutscene)
            {
                if (++s_nonCutsceneGameplayFrames >= 30u && HasSwappedCutsceneActor())
                {
                    PurgeCutsceneActors();
                    std::fprintf(stderr, "[char-mod] vex-summon: purged stale cutscene actor(s) after gameplay resumed\n");
                    std::fflush(stderr);
                }
            }
            else
            {
                s_nonCutsceneGameplayFrames = 0u;
            }

            // 1. If switched away from Vex OR entering a cutscene, cleanly release any active Allied Demons
            // so allies never photobomb cutscenes or risk being orphaned across cutscene resets!
            const bool isCj = (desired == (-1));
            if (!isVex || inCutscene)
            {
                if (g_allyDemonCount > 0)
                    DismissAllAllyDemons(rdram, ctx, runtime, false);
                g_pendingSummonCmd.store(0, std::memory_order_relaxed);
                g_queuedSummonKind = 0u;
                if (isCj)
                {
                    const int64_t cjNow = NowMonoMs();
                    PruneExpiredAllyChildren(cjNow);
                    StepCjPhysicsAndCombat(rdram, ctx, runtime, plAddr, gameplayActive, cjNow);
                    if (gameplayActive)
                        StepVexFireballTrails(rdram, ctx, runtime, cjNow);
                }
                g_origEmManageMain(rdram, ctx, runtime);
                return;
            }

            // 2. Restore any save-state Allied Demons right after Quick Load, then prune dead/expired
            if (g_needRestoreAlliesAfterLoad && gameplayActive)
                RestoreAllyStateFromRdram(rdram);

            const int64_t now = NowMonoMs();
            PruneExpiredAllyChildren(now);
            if (gameplayActive)
            {
                FirePendingVexFireballs(rdram, ctx, runtime, plAddr, now);
                StepVexFireballTrails(rdram, ctx, runtime, now);
            }

            const int prevAllyCount = g_allyDemonCount;
            for (int i = 0; i < g_allyDemonCount; )
            {
                const uint32_t em = g_allyDemons[i].objAddr;
                const bool inList = IsEmInManageList(rdram, em);
                const bool alive = inList && ValidRdram(em, 0x570u) &&
                                   ((ReadU32(rdram, em + 0x250u) & 0x80000000u) == 0u) &&
                                   (ReadI16(rdram, em + 0x54au) > 0);
                const bool expired = (now >= g_allyDemons[i].expireMs);
                if (!alive || expired)
                {
                    if (g_allyDemons[i].grabbedByEm != 0u)
                        ReleaseGrabberFromHold(rdram, g_allyDemons[i].grabbedByEm, g_allyDemons[i].grabberStartF5);
                    if (inList && expired && g_fnEmManageReleaseEm)
                    {
                        ForceReleaseAllyEm(rdram, ctx, runtime, em);
                    }
                    else if (inList && !alive)
                    {
                        TrackDyingAllyAddr(em);
                    }
                    for (int j = i; j + 1 < g_allyDemonCount; ++j)
                        g_allyDemons[j] = g_allyDemons[j + 1];
                    --g_allyDemonCount;
                    continue;
                }
                // Leash warp if ally somehow falls >28m behind Vex across a large stage
                if (gameplayActive)
                {
                    const uint32_t ep = ReadU32(rdram, em + 0xf0u);
                    const uint32_t pp = ReadU32(rdram, plAddr + 0xf0u);
                    if (ValidRdram(ep, 12u) && ValidRdram(pp, 12u))
                    {
                        const float dx = ReadF32(rdram, ep + 0u) - ReadF32(rdram, pp + 0u);
                        const float dz = ReadF32(rdram, ep + 8u) - ReadF32(rdram, pp + 8u);
                        if (dx * dx + dz * dz > 28.0f * 28.0f)
                        {
                            if (g_allyDemons[i].grabbedByEm != 0u)
                            {
                                ReleaseGrabberFromHold(rdram, g_allyDemons[i].grabbedByEm, g_allyDemons[i].grabberStartF5);
                                g_allyDemons[i].grabbedByEm = 0u;
                                g_allyDemons[i].grabAnimStarted = false;
                            }
                            const float yaw = ReadF32(rdram, plAddr + 0x104u);
                            const float side = (i == 0) ? 1.8f : -1.8f;
                            WriteF32(rdram, ep + 0u, ReadF32(rdram, pp + 0u) + std::cos(yaw) * side);
                            WriteF32(rdram, ep + 4u, ReadF32(rdram, pp + 4u) + 0.05f);
                            WriteF32(rdram, ep + 8u, ReadF32(rdram, pp + 8u) - std::sin(yaw) * side);
                        }
                    }
                }
                ++i;
            }
            if (g_allyDemonCount != prevAllyCount)
                SyncAllyStateToRdram(rdram);

            // 2b. Orphaned Allied Demon sweeper: if any previously summoned Allied Demon is still
            // alive in cEmManage after leaving g_allyDemons (hp > 0, not in g_dyingAllyAddrs), it
            // would run vanilla enemy AI targeting Vex while keeping team=0 (unkillable & 0 dmg)
            // and block stage progression gates. Purge it immediately!
            if (gameplayActive && g_fnEmManageReleaseEm && ValidRdram(kAddrEmManage, 0x510u))
            {
                std::vector<uint32_t> orphans;
                uint32_t node = ReadU32(rdram, kAddrEmManage + 0x500u);
                for (int guard = 0; guard < 128 && ValidRdram(node, 0x14u); ++guard)
                {
                    const uint32_t em = ReadU32(rdram, node + 0x08u);
                    node = ReadU32(rdram, node + 0x04u);
                    if (em == 0u || !IsOrphanedAllyDemon(rdram, em))
                        continue;
                    const int16_t hp = ReadI16(rdram, em + 0x54au);
                    const uint32_t fl = ReadU32(rdram, em + 0x250u);
                    // Allow a genuinely dying ally (hp <= 0 && in g_dyingAllyAddrs) to play its
                    // death dissolve, but immediately purge any still-living (hp > 0) orphan!
                    if (hp > 0 || !IsDyingAllyAddr(em) || ((fl & 0x80000000u) == 0u))
                        orphans.push_back(em);
                }
                for (uint32_t em : orphans)
                {
                    std::fprintf(stderr,
                                 "[char-mod] vex-summon: purged orphaned ally demon em=0x%08x (hp=%d fl=0x%x)\n",
                                 em, static_cast<int>(ReadI16(rdram, em + 0x54au)),
                                 ReadU32(rdram, em + 0x250u));
                    std::fflush(stderr);
                    ForceReleaseAllyEm(rdram, ctx, runtime, em);
                }
            }

            // 3. Advance non-blocking em20.dat preloader & dispatch pending summon/dismiss commands
            if (gameplayActive && g_allyProxyAddr != 0u && g_summonSetParamAddr != 0u)
            {
                StepEm20AsyncPreloader(rdram, ctx, runtime);

                const int cmd = g_pendingSummonCmd.exchange(0, std::memory_order_acq_rel);
                if (cmd == -1)
                {
                    g_queuedSummonKind = 0u;
                    DismissAllAllyDemons(rdram, ctx, runtime, true);
                }
                else if (cmd >= 1 && cmd <= 4)
                {
                    int tier = cmd;
                    if (cmd == 4)
                    {
                        tier = g_selectedSummonTier.load(std::memory_order_relaxed);
                        if (tier < 1 || tier > 3) tier = 1;
                    }
                    else
                    {
                        g_selectedSummonTier.store(tier, std::memory_order_relaxed);
                    }
                    TrySpawnAllyDemon(rdram, ctx, runtime, TierToDemonKind(tier), false);
                }
                else if (g_queuedSummonKind != 0u && g_em20LoadState == 3)
                {
                    const uint32_t qKind = g_queuedSummonKind;
                    const bool qFree = g_queuedSummonFree;
                    g_queuedSummonKind = 0u;
                    g_queuedSummonFree = false;
                    TrySpawnAllyDemon(rdram, ctx, runtime, qKind, qFree);
                }
            }
            UpdateSummonHudStatus();

            // Belt-and-suspenders lock-on guard: never let cPl::m_lockTarget (+0x640) or m_grabTarget (+0x694) hold an Allied Demon!
            if (g_allyDemonCount > 0)
            {
                const uint32_t plAddr = ReadU32(rdram, kAddrPlayerPtr);
                if (ValidRdram(plAddr, 0x6a0u))
                {
                    const uint32_t lockTgt = ReadU32(rdram, plAddr + 0x640u);
                    if (lockTgt != 0u && IsAllyDemon(lockTgt))
                        WriteU32(rdram, plAddr + 0x640u, 0u);
                    const uint32_t grabTgt = ReadU32(rdram, plAddr + 0x694u);
                    if (grabTgt != 0u && IsAllyDemon(grabTgt))
                        WriteU32(rdram, plAddr + 0x694u, 0u);
                }
            }

            const uint32_t origRa = ReadCtxU32(ctx, kCtxRa);
            g_origEmManageMain(rdram, ctx, runtime);
            // Hide Allied Demons from cEmManage+0x500/+0x508 immediately after cEmManage_Main completes
            // so ColiseumBattle, cOm doors/barriers, cScenario_move, and ALL cTaskWork stage EE threads
            // NEVER count Allied Demons as enemies — restored cleanly at Trans_0x15fba8 before VSync!
            if ((g_allyDemonCount > 0 || isVex) && ReadCtxU32(ctx, kCtxPc) == origRa)
                HideAlliesFromEmList(rdram);
        }

        void HookEm00Move(uint8_t *rdram, void *ctx, void *runtime)
        {
            CheckAndHandleSaveStateLoad(rdram);
            if (g_allyListHide.active)
                RestoreAlliesToEmList(rdram);
            const uint32_t emAddr = ReadCtxU32(ctx, kCtxA0);
            if (g_allyDemonCount > 0 && IsAllyDemon(emAddr) &&
                (g_allyProxyAddr == 0u || !ValidRdram(g_allyProxyAddr, 0x1780u)))
            {
                // First frame right after Quick Load before HookCalcParts re-stages g_allyProxyAddr:
                // NEVER run vanilla enemy AI on an Allied Demon without its shadow proxy (would target Vex)!
                WriteCtxPc(ctx, ReadCtxU32(ctx, kCtxRa));
                return;
            }
            if (g_allyDemonCount <= 0 || g_allyProxyAddr == 0u || !ValidRdram(g_allyProxyAddr, 0x1780u))
            {
                // Even with 0 active allies, watch confirmed cEm00::DamageCheck HP drops for:
                //   1) Vex's real flying Demon Fireballs (cOmbe) -> explode on impact + self-destruct!
                //   2) Vex's melee Fire Launch / Demon-Arm Crit impact VFX!
                const int curM = g_desiredModel.load(std::memory_order_relaxed);
                const bool isSummonerActive = (curM == static_cast<int>(CharacterModel::Summoner));
                const bool isCjActive = (curM == (-1));
                const bool watchHit = (isSummonerActive || isCjActive) &&
                                      (g_allyChildActiveCount > 0 || (isSummonerActive && NowMonoMs() < g_vexFireHitUntilMs)) &&
                                      ValidRdram(emAddr, 0x560u);
                const int16_t preHp = watchHit ? ReadI16(rdram, emAddr + 0x54au) : 0;
                g_origEm00Move(rdram, ctx, runtime);
                if (watchHit && ReadI16(rdram, emAddr + 0x54au) < preHp)
                {
                    const int16_t postHp = ReadI16(rdram, emAddr + 0x54au);
                    const uint32_t realPl = ReadU32(rdram, kAddrPlayerPtr);
                    const uint32_t tk = ReadU32(rdram, emAddr + 0x698u);
                    const uint32_t atk = ValidRdram(tk, 0x50u) ? ReadU32(rdram, tk + 0x34u) : 0u;
                    const uint32_t ep = ReadU32(rdram, emAddr + 0xf0u);
                    if (IsVexFireballObj(atk))
                    {
                        if (ValidRdram(ep, 12u))
                        {
                            const float ex = ReadF32(rdram, ep + 0u);
                            const float ey = ReadF32(rdram, ep + 4u);
                            const float ez = ReadF32(rdram, ep + 8u);
                            SpawnFireVfxAt(rdram, ctx, runtime, ex, ey + 0.95f, ez, 0x58u, 0x41u, isCjActive ? 1.45f : 1.15f);
                            SpawnFireVfxAt(rdram, ctx, runtime, ex, ey + 1.05f, ez, 0u, 0x4fu, isCjActive ? 1.25f : 0.95f);
                            if (isCjActive)
                            {
                                PlaySummonerSe(rdram, ctx, runtime, 0x0019u);
                                // RPG AoE blast splash on nearby hostile thugs (4.5m radius)!
                                uint32_t sNode = ReadU32(rdram, kAddrEmManage + 0x500u);
                                for (int sg = 0; sg < 128 && ValidRdram(sNode, 0x14u); ++sg)
                                {
                                    const uint32_t sc = ReadU32(rdram, sNode + 0x08u);
                                    sNode = ReadU32(rdram, sNode + 0x04u);
                                    if (sc == 0u || sc == emAddr || !ValidRdram(sc, 0x570u))
                                        continue;
                                    if ((ReadU32(rdram, sc + 0x250u) & 0x80000000u) != 0u || ReadI16(rdram, sc + 0x54au) <= 0)
                                        continue;
                                    const uint32_t scp = ReadU32(rdram, sc + 0xf0u);
                                    if (!ValidRdram(scp, 12u))
                                        continue;
                                    const float sdx = ReadF32(rdram, scp + 0u) - ex;
                                    const float sdz = ReadF32(rdram, scp + 8u) - ez;
                                    const float sd = std::hypot(sdx, sdz);
                                    if (sd <= 4.5f)
                                    {
                                        const int16_t shp = ReadI16(rdram, sc + 0x54au);
                                        const int16_t newHp = static_cast<int16_t>(std::max<int>(0, static_cast<int>(shp) - 70));
                                        WriteI16(rdram, sc + 0x54au, newHp);
                                        if (sd > 0.05f)
                                        {
                                            WriteF32(rdram, scp + 0u, ReadF32(rdram, scp + 0u) + (sdx / sd) * 1.4f);
                                            WriteF32(rdram, scp + 8u, ReadF32(rdram, scp + 8u) + (sdz / sd) * 1.4f);
                                        }
                                    }
                                }
                                g_cj.bonusCash += 150;
                                g_cj.wantedStars = std::min(6, g_cj.wantedStars + 1);
                                g_cj.lastCrimeMs = NowMonoMs();
                                SetCjBanner(4, 1800); // RESPECT +
                                SyncCjStateToRdram(rdram);
                                UpdateCjHudAtomics();
                            }
                        }
                        if (ValidRdram(atk, 0x300u))
                            rdram[atk + 0x2f4u] = 1u; // Explode & retire projectile cleanly!
                        UntrackAllyChildObj(atk);
                        const uint32_t pwr = ValidRdram(tk, 0x50u) ? ReadU32(rdram, tk + 0x4cu) : 0u;
                        std::fprintf(stderr,
                                     "[char-mod] %s HIT: HOSTILE em=0x%08x(id=0x%04x) hp %d -> %d (0x%08x pwr=%u)\n",
                                     isCjActive ? "cj-rpg" : "vex-fireball",
                                     emAddr, ReadU16(rdram, emAddr + 0x2feu),
                                     static_cast<int>(preHp), static_cast<int>(postHp), atk, pwr);
                        std::fflush(stderr);
                    }
                    else if (atk == realPl && NowMonoMs() < g_vexFireHitUntilMs)
                    {
                        if (ValidRdram(ep, 12u))
                        {
                            const float ex = ReadF32(rdram, ep + 0u);
                            const float ey = ReadF32(rdram, ep + 4u);
                            const float ez = ReadF32(rdram, ep + 8u);
                            if (g_vexFireHitIsLauncher)
                            {
                                SpawnFireVfxAt(rdram, ctx, runtime, ex, ey + 0.85f, ez, 0u, 0x40u, 0.90f);
                                SpawnFireVfxAt(rdram, ctx, runtime, ex, ey + 1.05f, ez, 0u, 0x4fu, 1.00f);
                            }
                            else
                            {
                                SpawnFireVfxAt(rdram, ctx, runtime, ex, ey + 0.90f, ez, 0u, 0x4fu, 0.95f);
                            }
                        }
                        g_vexFireHitUntilMs = 0;
                    }
                }
                return;
            }

            const uint32_t realPl = ReadU32(rdram, kAddrPlayerPtr);
            if (!ValidRdram(realPl, 0x1700u) || !ValidRdram(emAddr, 0x570u))
            {
                g_origEm00Move(rdram, ctx, runtime);
                return;
            }

            const uint32_t plPosPtr = ReadU32(rdram, realPl + 0xf0u);
            const uint32_t emPosPtr = ReadU32(rdram, emAddr + 0xf0u);
            if (!ValidRdram(plPosPtr, 12u) || !ValidRdram(emPosPtr, 12u))
            {
                g_origEm00Move(rdram, ctx, runtime);
                return;
            }

            const float plX = ReadF32(rdram, plPosPtr + 0u);
            const float plY = ReadF32(rdram, plPosPtr + 4u);
            const float plZ = ReadF32(rdram, plPosPtr + 8u);
            const float plYaw = ReadF32(rdram, realPl + 0x104u);
            const float emX = ReadF32(rdram, emPosPtr + 0u);
            const float emY = ReadF32(rdram, emPosPtr + 4u);
            const float emZ = ReadF32(rdram, emPosPtr + 8u);

            // CASE 1: HOSTILE ENEMY -> Redirect aggro toward a nearby live Allied Demon when closer than Vex
            // (or split room aggro naturally so enemies brawl BOTH Allied Demons and Vex!)
            // NOTE: Uses g_hostileTargetsAlly (NOT g_activeAllyDemon!) so hostile enemy keeps team=1 and hits team=0 allies!
            // Never redirect non-hostile NPCs / Town Citizens (objId >= 0x0280: cEma2/cEma4/cEma6/cEmad)!
            if (!IsAllyDemon(emAddr))
            {
                if (!IsHostileEnemyObjId(ReadU16(rdram, emAddr + 0x2feu)))
                {
                    g_origEm00Move(rdram, ctx, runtime);
                    return;
                }
                const int64_t nowMs = NowMonoMs();
                const int16_t hHpBefore = ReadI16(rdram, emAddr + 0x54au);

                // Check if THIS hostile is currently holding an Allied Demon in a grab/catch!
                AllyDemon *heldAlly = FindAllyGrabbedBy(emAddr);
                bool activelyHoldingAlly = false;
                if (heldAlly != nullptr)
                {
                    const uint32_t al = heldAlly->objAddr;
                    const bool allyAlive = ValidRdram(al, 0x570u) &&
                                           ((ReadU32(rdram, al + 0x250u) & 0x80000000u) == 0u) &&
                                           (ReadI16(rdram, al + 0x54au) > 0);
                    const uint8_t curEmF4 = ReadU8(rdram, emAddr + 0x2f4u);
                    const uint8_t curEmF5 = ReadU8(rdram, emAddr + 0x2f5u);
                    const bool grabberInHoldState = (curEmF4 == 0u) &&
                                                    ((curEmF5 >= 76u && curEmF5 <= 100u) ||
                                                     (heldAlly->grabberStartF5 != 0u && curEmF5 == heldAlly->grabberStartF5));
                    // Detect when the grabber naturally finished its hold/throw animation (after >=350ms grace)
                    const bool grabberFinishedNaturally = (curEmF4 == 0u) && !grabberInHoldState &&
                                                          ((nowMs - heldAlly->grabStartMs) >= 350);
                    const bool grabberInterrupted = (hHpBefore <= 0) ||
                                                    (hHpBefore < heldAlly->grabberStartHp) ||
                                                    (curEmF4 != 0u);
                    const bool holdTimedOut = (nowMs >= heldAlly->grabUntilMs);
                    if (!allyAlive || grabberInterrupted || holdTimedOut ||
                        (grabberFinishedNaturally && heldAlly->grabPhase == 0u))
                    {
                        if (allyAlive && !grabberInterrupted && (grabberFinishedNaturally || holdTimedOut))
                        {
                            const int16_t curHp = ReadI16(rdram, al + 0x54au);
                            const int16_t newHp = static_cast<int16_t>(std::max<int>(0, static_cast<int>(curHp) - 20));
                            WriteI16(rdram, al + 0x54au, newHp);
                            const uint32_t ap = ReadU32(rdram, al + 0xf0u);
                            if (ValidRdram(ap, 12u))
                            {
                                SpawnFireVfxAt(rdram, ctx, runtime,
                                               ReadF32(rdram, ap + 0u), ReadF32(rdram, ap + 4u) + 0.90f, ReadF32(rdram, ap + 8u),
                                               0u, 0x4fu, 0.72f);
                            }
                        }
                        if (!grabberInterrupted && grabberInHoldState)
                            ReleaseGrabberFromHold(rdram, emAddr, heldAlly->grabberStartF5);
                        if (g_allyGrabLogCount < 40u)
                        {
                            ++g_allyGrabLogCount;
                            std::fprintf(stderr,
                                         "[char-mod] vex-brawl GRAB: ALLY-RELEASED (%s) ally=0x%08x from HOSTILE=0x%08x hp=%d\n",
                                         grabberInterrupted ? "RESCUED"
                                         : (grabberFinishedNaturally ? "ANIM-FINISH"
                                            : (holdTimedOut ? "HOLD-FINISH" : "ALLY-KO")),
                                         al, emAddr, allyAlive ? static_cast<int>(ReadI16(rdram, al + 0x54au)) : 0);
                            std::fflush(stderr);
                        }
                        FinishAllyGrabCleanly(rdram, *heldAlly, nowMs, grabberInterrupted || holdTimedOut, ctx, runtime);
                        heldAlly = nullptr;
                    }
                    else if (!grabberFinishedNaturally)
                    {
                        activelyHoldingAlly = true;
                    }
                }

                // CRITICAL PAIRED-ACTION & HIT-STATE PROTECTION (fixes Spank/Pummel/Choke/Suplex misalignment
                // and permanent invincible/frozen enemy softlock when Allied Demons are spawned!):
                // NEVER substitute g_allyProxyAddr when emAddr is in ANY non-normal state (em+0x2f4 != 0:
                // dizzy, hit, knockdown, paired Circle victim 2f5=28..39, death, boss phase) OR locked with realPl!
                const bool lockedWithRealPl = IsHostileLockedWithRealPlayer(rdram, emAddr, realPl, activelyHoldingAlly);
                if (lockedWithRealPl && activelyHoldingAlly && heldAlly != nullptr)
                {
                    FinishAllyGrabCleanly(rdram, *heldAlly, nowMs, true, ctx, runtime);
                    heldAlly = nullptr;
                    activelyHoldingAlly = false;
                }

                uint32_t bestAlly = 0u;
                AllyDemon *bestAllyEntry = nullptr;
                float bestAllyDist = 1e9f;
                if (!lockedWithRealPl)
                {
                    if (activelyHoldingAlly && heldAlly != nullptr)
                    {
                        bestAlly = heldAlly->objAddr;
                        bestAllyEntry = heldAlly;
                        const uint32_t ap = ReadU32(rdram, bestAlly + 0xf0u);
                        bestAllyDist = ValidRdram(ap, 12u)
                                           ? std::hypot(ReadF32(rdram, ap + 0u) - emX, ReadF32(rdram, ap + 8u) - emZ)
                                           : 0.90f;
                    }
                    else
                    {
                        for (int i = 0; i < g_allyDemonCount; ++i)
                        {
                            const uint32_t al = g_allyDemons[i].objAddr;
                            if (al == 0u || !ValidRdram(al, 0x570u))
                                continue;
                            if ((ReadU32(rdram, al + 0x250u) & 0x80000000u) != 0u || ReadI16(rdram, al + 0x54au) <= 0)
                                continue;
                            const uint32_t ap = ReadU32(rdram, al + 0xf0u);
                            if (!ValidRdram(ap, 12u))
                                continue;
                            const float d = std::hypot(ReadF32(rdram, ap + 0u) - emX, ReadF32(rdram, ap + 8u) - emZ);
                            if (d < bestAllyDist)
                            {
                                bestAllyDist = d;
                                bestAlly = al;
                                bestAllyEntry = &g_allyDemons[i];
                            }
                        }
                    }
                }
                const float distToPl = std::hypot(plX - emX, plZ - emZ);
                const uint8_t curHostileF4 = ReadU8(rdram, emAddr + 0x2f4u);
                const uint8_t curHostileF5 = ReadU8(rdram, emAddr + 0x2f5u);
                const bool inGrabApproachNearAlly = (curHostileF4 == 0u && curHostileF5 == 0x4bu &&
                                                     bestAlly != 0u && bestAllyDist < 5.5f &&
                                                     bestAllyDist < distToPl + 1.5f);
                const bool preferAlly = !lockedWithRealPl &&
                                        (activelyHoldingAlly || inGrabApproachNearAlly ||
                                         ((bestAlly != 0u) && (bestAllyDist < 18.0f) &&
                                          (bestAllyDist < distToPl * 1.15f || bestAllyDist < 6.0f)));
                if (preferAlly)
                {
                    const uint32_t ap = ReadU32(rdram, bestAlly + 0xf0u);
                    std::memcpy(rdram + g_allyProxyAddr, rdram + realPl, 0x1700u);
                    std::memcpy(rdram + g_allyProxyAddr + 0x80u, rdram + bestAlly + 0x80u, 0x40u);
                    const uint32_t proxyPosAddr = g_allyProxyAddr + 0x1740u;
                    const float ax = ReadF32(rdram, ap + 0u);
                    const float ay = ReadF32(rdram, ap + 4u);
                    const float az = ReadF32(rdram, ap + 8u);
                    const float proxyYaw = activelyHoldingAlly
                                               ? ReadF32(rdram, bestAlly + 0x104u)
                                               : std::atan2(emX - ax, emZ - az);
                    WriteF32(rdram, proxyPosAddr + 0u, ax);
                    WriteF32(rdram, proxyPosAddr + 4u, ay);
                    WriteF32(rdram, proxyPosAddr + 8u, az);
                    WriteF32(rdram, proxyPosAddr + 12u, 1.0f);
                    WriteF32(rdram, g_allyProxyAddr + 0xb0u, ax);
                    WriteF32(rdram, g_allyProxyAddr + 0xb4u, ay);
                    WriteF32(rdram, g_allyProxyAddr + 0xb8u, az);
                    WriteF32(rdram, g_allyProxyAddr + 0x630u, ax);
                    WriteF32(rdram, g_allyProxyAddr + 0x634u, ay);
                    WriteF32(rdram, g_allyProxyAddr + 0x638u, az);
                    WriteF32(rdram, g_allyProxyAddr + 0x63cu, 1.0f);
                    WriteU32(rdram, g_allyProxyAddr + 0xf0u, proxyPosAddr);
                    WriteF32(rdram, g_allyProxyAddr + 0x100u, 0.0f);
                    WriteF32(rdram, g_allyProxyAddr + 0x104u, proxyYaw);
                    WriteF32(rdram, g_allyProxyAddr + 0x108u, 0.0f);
                    WriteF32(rdram, g_allyProxyAddr + 0x550u, 0.0f);
                    WriteF32(rdram, g_allyProxyAddr + 0x554u, 0.0f);
                    WriteF32(rdram, g_allyProxyAddr + 0x558u, 0.0f);
                    WriteF32(rdram, g_allyProxyAddr + 0x55cu, 0.0f);
                    WriteU32(rdram, g_allyProxyAddr + 0x640u, 0u);
                    WriteI16(rdram, g_allyProxyAddr + 0x54au, ReadI16(rdram, bestAlly + 0x54au));
                    WriteU32(rdram, g_allyProxyAddr + 0x15f4u, ReadU32(rdram, g_allyProxyAddr + 0x15f4u) & ~0x1000u);
                    // Grabbing an Allied Demon NEVER touches realPl — do NOT gate on realPlBusySpecial
                    // and allow grab-lunges/charges/whips starting up to 8.0m away!
                    const bool allyCanBeGrabbed = (bestAllyDist < 8.0f) &&
                                                  (bestAllyEntry != nullptr &&
                                                   bestAllyEntry->grabbedByEm == 0u &&
                                                   nowMs >= bestAllyEntry->grabCooldownUntilMs);
                    WriteF32(rdram, g_allyProxyAddr + 0x54cu, allyCanBeGrabbed ? 0.0f : 5.0f);
                    uint8_t preProxyF6 = 0u;
                    if (activelyHoldingAlly && heldAlly != nullptr)
                    {
                        preProxyF6 = heldAlly->grabProxyF6;
                        rdram[g_allyProxyAddr + 0x2f4u] = heldAlly->grabCatchF4;
                        rdram[g_allyProxyAddr + 0x2f5u] = heldAlly->grabCatchF5;
                        rdram[g_allyProxyAddr + 0x2f6u] = preProxyF6;
                        rdram[g_allyProxyAddr + 0x2f7u] = 0u;
                        WriteU32(rdram, g_allyProxyAddr + 0x694u, emAddr);
                    }
                    else
                    {
                        rdram[g_allyProxyAddr + 0x2f4u] = 0u;
                        rdram[g_allyProxyAddr + 0x2f5u] = 0u;
                        rdram[g_allyProxyAddr + 0x2f6u] = 0u;
                        rdram[g_allyProxyAddr + 0x2f7u] = 0u;
                        WriteU32(rdram, g_allyProxyAddr + 0x694u, 0u);
                    }

                    if (!activelyHoldingAlly && ValidRdram(emAddr, 0x1770u) && bestAllyDist < 8.5f)
                    {
                        WriteF32(rdram, emAddr + 0x1690u, ax);
                        WriteF32(rdram, emAddr + 0x1694u, ay);
                        WriteF32(rdram, emAddr + 0x1698u, az);
                        WriteF32(rdram, emAddr + 0x618u, bestAllyDist * bestAllyDist);
                        WriteU32(rdram, emAddr + 0x16d0u, ReadU32(rdram, emAddr + 0x16d0u) | 0x00200000u);
                        if (ReadI32(rdram, emAddr + 0x16dcu) > 28)
                            WriteU32(rdram, emAddr + 0x16dcu, 28u);
                    }

                    struct HostileTargetGuard
                    {
                        uint8_t *mem;
                        bool prev;
                        bool prevHolding;
                        uint32_t prevAllyAddr;
                        float prevRealDist;
                        bool clearCd;
                        bool setHoldFlag;
                        uint32_t saved510;
                        uint32_t saved514;
                        uint8_t saved53c;
                        HostileTargetGuard(uint8_t *m, uint32_t targetAlly, float realPlDist,
                                           bool closeBrawl, bool holdingAlly)
                            : mem(m), prev(g_hostileTargetsAlly),
                              prevHolding(g_hostileHoldingAlly),
                              prevAllyAddr(g_hostileTargetAllyAddr),
                              prevRealDist(g_hostileRealDistToPl),
                              clearCd(closeBrawl && !holdingAlly && ValidRdram(kAddrEmManage, 0x540u)),
                              setHoldFlag(holdingAlly && ValidRdram(kAddrEmManage, 0x540u)),
                              saved510(0u), saved514(0u), saved53c(0u)
                        {
                            g_hostileTargetsAlly = true;
                            g_hostileHoldingAlly = holdingAlly;
                            g_hostileTargetAllyAddr = targetAlly;
                            g_hostileRealDistToPl = realPlDist;
                            if (clearCd)
                            {
                                saved510 = ReadU32(mem, kAddrEmManage + 0x510u);
                                saved514 = ReadU32(mem, kAddrEmManage + 0x514u);
                                WriteU32(mem, kAddrEmManage + 0x510u, 0u);
                                WriteU32(mem, kAddrEmManage + 0x514u, 0u);
                            }
                            if (setHoldFlag)
                            {
                                saved53c = mem[kAddrEmManage + 0x53cu];
                                mem[kAddrEmManage + 0x53cu] = 2u;
                            }
                        }
                        ~HostileTargetGuard()
                        {
                            if (setHoldFlag)
                                mem[kAddrEmManage + 0x53cu] = saved53c;
                            if (clearCd)
                            {
                                WriteU32(mem, kAddrEmManage + 0x510u, saved510);
                                WriteU32(mem, kAddrEmManage + 0x514u, saved514);
                            }
                            g_hostileRealDistToPl = prevRealDist;
                            g_hostileTargetAllyAddr = prevAllyAddr;
                            g_hostileHoldingAlly = prevHolding;
                            g_hostileTargetsAlly = prev;
                        }
                    } hGuard(rdram, bestAlly, distToPl, bestAllyDist < 7.0f, activelyHoldingAlly);
                    g_origEm00Move(rdram, ctx, runtime);

                    // Restore true squared distance to Vex on em+0x618 so external Circle-prompt/camera checks
                    // NEVER confuse Ally's proximity with Vex's proximity!
                    if (ValidRdram(emAddr, 0x620u))
                        WriteF32(rdram, emAddr + 0x618u, distToPl * distToPl);

                    // Lockstep paired-grab handshake:
                    //   1) If grabberEm just advanced proxy+0x2f6 (e.g. 1 -> 2 slam/throw finisher or 1 -> 4 escape!),
                    //      immediately play the EXACT paired Phase-2 victim animation (func_0023a300) onto heldAlly!
                    //   2) If grabberEm exited its hold state while heldAlly wasn't running a finisher, release cleanly!
                    if (activelyHoldingAlly && heldAlly != nullptr && heldAlly->grabbedByEm == emAddr)
                    {
                        const uint8_t postProxyF6 = rdram[g_allyProxyAddr + 0x2f6u];
                        if (postProxyF6 != preProxyF6 && postProxyF6 >= 2u && heldAlly->grabPhase == 0u)
                        {
                            heldAlly->grabProxyF6 = postProxyF6;
                            heldAlly->grabPhase = 1u;
                            heldAlly->grabUntilMs = std::max(heldAlly->grabUntilMs, nowMs + 2400);
                            const int16_t nextMot = (postProxyF6 >= 4u && heldAlly->grabEscapeMotIdx >= 0)
                                                        ? heldAlly->grabEscapeMotIdx
                                                        : ((heldAlly->grabFinishMotIdx >= 0)
                                                               ? heldAlly->grabFinishMotIdx
                                                               : heldAlly->grabEscapeMotIdx);
                            if (!heldAlly->grabFallbackHold && nextMot >= 0)
                            {
                                PlayPairedCatchMot(rdram, ctx, runtime, emAddr, heldAlly->objAddr, nextMot);
                            }
                        }
                        const uint8_t postEmF4 = ReadU8(rdram, emAddr + 0x2f4u);
                        const uint8_t postEmF5 = ReadU8(rdram, emAddr + 0x2f5u);
                        const bool stillHolding = (postEmF4 == 0u) &&
                                                  ((postEmF5 >= 76u && postEmF5 <= 100u) ||
                                                   (heldAlly->grabberStartF5 != 0u && postEmF5 == heldAlly->grabberStartF5));
                        if (!stillHolding && (nowMs - heldAlly->grabStartMs) >= 350 && heldAlly->grabPhase == 0u)
                        {
                            if (!heldAlly->grabFallbackHold && postEmF4 == 0u && heldAlly->grabFinishMotIdx >= 0)
                            {
                                // Grabber finished hold without bumping 2f6 -> play paired finish/slam MOT through motEnd!
                                heldAlly->grabPhase = 1u;
                                heldAlly->grabUntilMs = nowMs + 2200;
                                PlayPairedCatchMot(rdram, ctx, runtime, emAddr, heldAlly->objAddr, heldAlly->grabFinishMotIdx);
                            }
                            else
                            {
                                if (g_allyGrabLogCount < 40u)
                                {
                                    ++g_allyGrabLogCount;
                                    std::fprintf(stderr,
                                                 "[char-mod] vex-brawl GRAB: ALLY-RELEASED (GRABBER-EXIT f4=%u f5=%u) ally=0x%08x from HOSTILE=0x%08x hp=%d\n",
                                                 static_cast<unsigned>(postEmF4), static_cast<unsigned>(postEmF5),
                                                 heldAlly->objAddr, emAddr,
                                                 ValidRdram(heldAlly->objAddr, 0x550u) ? static_cast<int>(ReadI16(rdram, heldAlly->objAddr + 0x54au)) : 0);
                                    std::fflush(stderr);
                                }
                                FinishAllyGrabCleanly(rdram, *heldAlly, nowMs, postEmF4 != 0u, ctx, runtime);
                            }
                        }
                    }
                }
                else
                {
                    g_origEm00Move(rdram, ctx, runtime);
                }
                // Log real HP drops on hostile enemies (cEm00::DamageCheck runs INSIDE cEm00::Move!)
                const int16_t hHpAfter = ReadI16(rdram, emAddr + 0x54au);
                if (hHpAfter < hHpBefore)
                {
                    const uint32_t tk = ReadU32(rdram, emAddr + 0x698u);
                    const uint32_t atk = ValidRdram(tk, 0x50u) ? ReadU32(rdram, tk + 0x34u) : 0u;
                    const uint32_t pwr = ValidRdram(tk, 0x50u) ? ReadU32(rdram, tk + 0x4cu) : 0u;
                    const uint16_t htype = ValidRdram(tk, 0x50u) ? ReadU16(rdram, tk + 0x46u) : 0u;
                    const bool hitByVexFireball = IsVexFireballObj(atk);
                    if (hitByVexFireball)
                    {
                        const uint32_t ep = ReadU32(rdram, emAddr + 0xf0u);
                        if (ValidRdram(ep, 12u))
                        {
                            const float ex = ReadF32(rdram, ep + 0u);
                            const float ey = ReadF32(rdram, ep + 4u);
                            const float ez = ReadF32(rdram, ep + 8u);
                            SpawnFireVfxAt(rdram, ctx, runtime, ex, ey + 0.95f, ez, 0x58u, 0x41u, 1.15f);
                            SpawnFireVfxAt(rdram, ctx, runtime, ex, ey + 1.05f, ez, 0u, 0x4fu, 0.95f);
                        }
                        if (ValidRdram(atk, 0x300u))
                            rdram[atk + 0x2f4u] = 1u;
                        UntrackAllyChildObj(atk);
                        std::fprintf(stderr,
                                     "[char-mod] vex-fireball HIT: HOSTILE em=0x%08x(id=0x%04x) hp %d -> %d by VEX-FIREBALL(0x%08x pwr=%u)\n",
                                     emAddr, ReadU16(rdram, emAddr + 0x2feu),
                                     static_cast<int>(hHpBefore), static_cast<int>(hHpAfter), atk, pwr);
                        std::fflush(stderr);
                    }
                    else
                    {
                        const char *srcTag = (atk == realPl) ? "VEX" : (IsAllyOrAllyChild(atk) ? "ALLY-DEMON" : "OTHER");
                        static uint32_t s_hostileDmgLogs = 0u;
                        if (s_hostileDmgLogs < 50u)
                        {
                            ++s_hostileDmgLogs;
                            std::fprintf(stderr,
                                         "[char-mod] vex-brawl HIT: HOSTILE-TAKES-DMG em=0x%08x(id=0x%04x) hp %d -> %d by %s(0x%08x pwr=%u type=0x%x)\n",
                                         emAddr, ReadU16(rdram, emAddr + 0x2feu),
                                         static_cast<int>(hHpBefore), static_cast<int>(hHpAfter),
                                         srcTag, atk, pwr, htype);
                            std::fflush(stderr);
                        }
                        // Also trigger Vex Fire Launch / Crit impact VFX right on confirmed DamageCheck hit!
                        if (atk == realPl && NowMonoMs() < g_vexFireHitUntilMs)
                        {
                            const uint32_t ep = ReadU32(rdram, emAddr + 0xf0u);
                            if (ValidRdram(ep, 12u))
                            {
                                const float ex = ReadF32(rdram, ep + 0u);
                                const float ey = ReadF32(rdram, ep + 4u);
                                const float ez = ReadF32(rdram, ep + 8u);
                                if (g_vexFireHitIsLauncher)
                                {
                                    SpawnFireVfxAt(rdram, ctx, runtime, ex, ey + 0.85f, ez, 0u, 0x40u, 0.90f);
                                    SpawnFireVfxAt(rdram, ctx, runtime, ex, ey + 1.05f, ez, 0u, 0x4fu, 1.00f);
                                }
                                else
                                {
                                    SpawnFireVfxAt(rdram, ctx, runtime, ex, ey + 0.90f, ez, 0u, 0x4fu, 0.95f);
                                }
                            }
                            g_vexFireHitUntilMs = 0;
                        }
                    }
                }
                return;
            }

            // CASE 2: ALLIED DEMON -> Hunt hostile enemies relentlessly & STOP endless teleport-spamming!
            const int64_t now = NowMonoMs();

            // CASE 2A: If THIS Allied Demon is currently CAUGHT in an enemy's grab/catch hold,
            // run Capcom's EXACT native paired-grab victim pipeline (identical to when an enemy holds Gene/Vex!):
            //   1) Sync animation speed (+0x5a8) with the grabber so 60fps timing stays 100% frame-locked.
            //   2) Advance paired mtb3+SEQ (0x00157c18), apply paired root-rotation (0x0014f9f0) &
            //      root-translation (0x0014f928), and rebuild 3D bones (0x00149eb8) + world matrix (0x0014a038).
            //   3) React to the grab's own SEQ impact flags (+0x3ac & 3) for hit sparks & HP drain.
            AllyDemon *selfAlly = FindAllyDemonEntry(emAddr);
            if (selfAlly != nullptr && selfAlly->grabbedByEm == 0u && selfAlly->solidDisabled)
            {
                SetObjCollisionSolidActive(rdram, ctx, runtime, emAddr, true);
                selfAlly->solidDisabled = false;
            }
            if (selfAlly != nullptr && selfAlly->grabbedByEm != 0u)
            {
                const uint32_t gr = selfAlly->grabbedByEm;
                const bool grabberAlive = IsEmInManageList(rdram, gr) && ValidRdram(gr, 0x5c0u) &&
                                          ((ReadU32(rdram, gr + 0x250u) & 0x80000000u) == 0u) &&
                                          (ReadI16(rdram, gr + 0x54au) > 0);
                const uint8_t grF4 = grabberAlive ? ReadU8(rdram, gr + 0x2f4u) : 1u;
                const uint8_t grF5 = grabberAlive ? ReadU8(rdram, gr + 0x2f5u) : 0u;
                const bool grabberStillHolding = grabberAlive && (grF4 == 0u) &&
                                                 ((grF5 >= 76u && grF5 <= 100u) ||
                                                  (selfAlly->grabberStartF5 != 0u && grF5 == selfAlly->grabberStartF5) ||
                                                  ((now - selfAlly->grabStartMs) < 350));
                const bool canFinishSoloAnim = (!selfAlly->grabFallbackHold) &&
                                               (selfAlly->grabPhase >= 1u) && (now < selfAlly->grabUntilMs);
                if (!selfAlly->grabAnimStarted ||
                    (!grabberAlive && !canFinishSoloAnim) ||
                    (!grabberStillHolding && !canFinishSoloAnim) ||
                    now >= selfAlly->grabUntilMs + 250)
                {
                    if (grabberAlive && grabberStillHolding)
                        ReleaseGrabberFromHold(rdram, gr, selfAlly->grabberStartF5);
                    FinishAllyGrabCleanly(rdram, *selfAlly, now, !canFinishSoloAnim, ctx, runtime);
                }
                else
                {
                    if (!selfAlly->solidDisabled)
                    {
                        SetObjCollisionSolidActive(rdram, ctx, runtime, emAddr, false);
                        selfAlly->solidDisabled = true;
                    }
                    // Keep overhead red HP bar hidden and match grabber's exact playback speed (+0x5a8)!
                    if (ValidRdram(emAddr, 0x1770u))
                    {
                        rdram[emAddr + 0x616u] = 1u;
                        WriteU32(rdram, emAddr + 0x16dcu, 60u);
                        WriteU32(rdram, emAddr + 0x5f4u, 240u);
                    }
                    if (grabberAlive)
                    {
                        const float grSpd = ReadF32(rdram, gr + 0x5a8u);
                        if (std::isfinite(grSpd) && grSpd > 0.05f && grSpd <= 2.5f)
                            WriteF32(rdram, emAddr + 0x5a8u, grSpd);
                    }

                    // Advance Capcom's exact paired victim motion + root-motion + full 3-step IK skeleton pipeline!
                    uint32_t motEnded = 0u;
                    if (selfAlly->grabFallbackHold && grabberAlive)
                    {
                        // Ground-snapped beatdown/hold (e.g. ct=19 punch-flurry or enemy lacking paired slot):
                        // Pin cleanly to grabber's CURRENT XZ & yaw at fixed grabGroundY (never sinks/floats!),
                        // advance standing flinch motion, and solve full 2-bone Leg IK (0x00152a20)!
                        PinAllyToGrabberExact(rdram, emAddr, gr,
                                              selfAlly->grabLocalX, selfAlly->grabLocalZ,
                                              selfAlly->grabYawOff, selfAlly->grabGroundY);
                        if (g_fnIsMotEnd)
                            CallGuestFn(g_fnIsMotEnd, kFnIsMotEnd, rdram, ctx, runtime, emAddr);
                        RebuildAllySkeletonWithIK(rdram, ctx, runtime, emAddr);
                    }
                    else
                    {
                        float rootScale = 1.0f;
                        if (grabberAlive)
                        {
                            const float grS = ReadF32(rdram, gr + 0x110u);
                            const float alS = ReadF32(rdram, emAddr + 0x110u);
                            if (std::isfinite(grS) && std::isfinite(alS) && grS > 0.2f && alS > 0.2f)
                                rootScale = std::clamp(grS / alS, 0.5f, 2.0f);
                        }
                        if (g_fnIsMotEnd)
                            motEnded = CallGuestFn(g_fnIsMotEnd, kFnIsMotEnd, rdram, ctx, runtime, emAddr);
                        if (g_fnRootRotApply)
                            CallGuestFn(g_fnRootRotApply, kFnRootRotApply, rdram, ctx, runtime,
                                        emAddr, 0u, 0u, 0u, 0u, 0u, 0u, 0x80u, nullptr, true, 1.0f);
                        if (g_fnRootPosApply)
                            CallGuestFn(g_fnRootPosApply, kFnRootPosApply, rdram, ctx, runtime,
                                        emAddr, 0u, 0u, 0u, 0u, 0u, 0u, 0x80u, nullptr, true, rootScale);
                        RebuildAllySkeletonWithIK(rdram, ctx, runtime, emAddr);
                    }

                    // Trigger crisp hit sparks, flinch recoil, & HP drain right on the grab/grabber SEQ impact frames (+0x3ac & 3)
                    // (matching func_0011FD10 @ 0x11fefc, with a periodic fallback if a hold loop doesn't assert 0x3ac)!
                    const uint16_t allySeqFlags = ReadU16(rdram, emAddr + 0x3acu);
                    const uint16_t grabberSeqFlags = grabberAlive ? ReadU16(rdram, gr + 0x3acu) : 0u;
                    const uint16_t seqFlags = selfAlly->grabFallbackHold ? grabberSeqFlags : allySeqFlags;
                    const bool seqImpact = ((seqFlags & 0x0003u) != 0u) && ((now - selfAlly->grabLastSeqHitMs) >= 240);
                    const bool timerImpact = (now >= selfAlly->grabNextDmgMs);
                    if (seqImpact || timerImpact)
                    {
                        selfAlly->grabLastSeqHitMs = now;
                        selfAlly->grabNextDmgMs = now + 700;
                        if (selfAlly->grabFallbackHold)
                        {
                            // Visibly recoil on every punch during ct=19 / ground-flinch holds and immediately
                            // evaluate frame 0 + full 2-bone Leg IK so there is zero 1-frame stale pose!
                            selfAlly->grabFlinchStep = static_cast<uint8_t>((selfAlly->grabFlinchStep + 1u) % 3u);
                            if (PlayPl00GroundFlinchOnAlly(rdram, ctx, runtime, emAddr, selfAlly->grabFlinchStep))
                            {
                                if (g_fnIsMotEnd)
                                    CallGuestFn(g_fnIsMotEnd, kFnIsMotEnd, rdram, ctx, runtime, emAddr);
                                RebuildAllySkeletonWithIK(rdram, ctx, runtime, emAddr);
                            }
                        }
                        const int dmg = ((seqFlags & 0x0002u) != 0u) ? 20 : 12;
                        const int16_t curHp = ReadI16(rdram, emAddr + 0x54au);
                        const int16_t nextHp = static_cast<int16_t>(std::max<int>(0, static_cast<int>(curHp) - dmg));
                        WriteI16(rdram, emAddr + 0x54au, nextHp);
                        const float axNow = ReadF32(rdram, emPosPtr + 0u);
                        const float ayNow = ReadF32(rdram, emPosPtr + 4u);
                        const float azNow = ReadF32(rdram, emPosPtr + 8u);
                        SpawnFireVfxAt(rdram, ctx, runtime, axNow, ayNow + 0.95f, azNow, 0u, 0x4fu, 0.56f);
                        if (g_allyGrabLogCount < 40u)
                        {
                            ++g_allyGrabLogCount;
                            std::fprintf(stderr,
                                         "[char-mod] vex-brawl GRAB: ALLY-HOLD-DMG ally=0x%08x hp %d -> %d (seq=0x%x) heldBy=0x%08x\n",
                                         emAddr, static_cast<int>(curHp), static_cast<int>(nextHp),
                                         static_cast<unsigned>(seqFlags), gr);
                            std::fflush(stderr);
                        }
                        if (nextHp <= 0)
                        {
                            if (grabberAlive && grabberStillHolding)
                                ReleaseGrabberFromHold(rdram, gr, selfAlly->grabberStartF5);
                            FinishAllyGrabCleanly(rdram, *selfAlly, now, false, ctx, runtime);
                            WriteCtxPc(ctx, ReadCtxU32(ctx, kCtxRa));
                            return;
                        }
                    }

                    // Handle paired animation completion cleanly!
                    if (motEnded != 0u && !selfAlly->grabFallbackHold)
                    {
                        if (selfAlly->grabPhase == 0u && grabberStillHolding)
                        {
                            if (selfAlly->grabLoopMotIdx >= 0 && (now - selfAlly->grabStartMs) < 2500)
                            {
                                // Seamless entry -> looping hold transition (e.g. ct=3 mot 7->8, ct=4 11->12)!
                                if (!PlayPairedCatchMot(rdram, ctx, runtime, gr, emAddr, selfAlly->grabLoopMotIdx))
                                {
                                    selfAlly->grabFallbackHold = true;
                                    PlayPl00GroundFlinchOnAlly(rdram, ctx, runtime, emAddr, 0u);
                                }
                            }
                            else if (selfAlly->grabFinishMotIdx >= 0 && (now - selfAlly->grabStartMs) < 2500)
                            {
                                // Keep looping struggle/hold MOT in lockstep until grabber triggers phase-2 slam/throw!
                                if (!PlayPairedCatchMot(rdram, ctx, runtime, gr, emAddr, selfAlly->grabStartMotIdx))
                                {
                                    selfAlly->grabFallbackHold = true;
                                    PlayPl00GroundFlinchOnAlly(rdram, ctx, runtime, emAddr, 0u);
                                }
                            }
                            else if (selfAlly->grabFinishMotIdx >= 0)
                            {
                                // Intro/hold MOT finished while grabber still active -> chain seamlessly to finish MOT!
                                selfAlly->grabPhase = 1u;
                                selfAlly->grabUntilMs = std::max(selfAlly->grabUntilMs, now + 2200);
                                if (!PlayPairedCatchMot(rdram, ctx, runtime, gr, emAddr, selfAlly->grabFinishMotIdx))
                                    FinishAllyGrabCleanly(rdram, *selfAlly, now, true, ctx, runtime);
                            }
                            else
                            {
                                // Single-phase grab MOT ended cleanly!
                                if (grabberAlive && grabberStillHolding)
                                    ReleaseGrabberFromHold(rdram, gr, selfAlly->grabberStartF5);
                                FinishAllyGrabCleanly(rdram, *selfAlly, now, false, ctx, runtime);
                            }
                        }
                        else
                        {
                            // Finisher MOT ended cleanly!
                            if (grabberAlive && grabberStillHolding)
                                ReleaseGrabberFromHold(rdram, gr, selfAlly->grabberStartF5);
                            FinishAllyGrabCleanly(rdram, *selfAlly, now, false, ctx, runtime);
                        }
                    }
                    WriteCtxPc(ctx, ReadCtxU32(ctx, kCtxRa));
                    return;
                }
            }
            uint32_t bestEnemy = 0u;
            float bestScore = 1e9f;
            const bool recentHitValid = (g_vexLastHitEnemy != 0u && (now - g_vexLastHitMs) < 5000);

            uint32_t node = ReadU32(rdram, kAddrEmManage + 0x500u);
            for (int guard = 0; guard < 128 && ValidRdram(node, 0x14u); ++guard)
            {
                const uint32_t cand = ReadU32(rdram, node + 0x08u);
                node = ReadU32(rdram, node + 0x04u);
                if (cand == 0u || cand == emAddr || IsAllyDemon(cand) || !ValidRdram(cand, 0x620u))
                    continue;
                if (ReadU32(rdram, cand + 0x250u) & 0x80000000u)
                    continue;
                if (ReadI16(rdram, cand + 0x54au) <= 0)
                    continue;
                // Capcom's official hostile boundary (0x0200..0x027f + targetable flag 0x617==0):
                // excludes Town Citizens / NPCs (cEma2 0x02a2, cEma4 0x02a4, cEma6 0x02a6, cEmad 0x02ad, etc.)!
                if (!IsHostileEnemyTarget(rdram, cand))
                    continue;
                // Never pile onto or interrupt a hostile enemy while Vex is Pummeling/Spanking/Suplexing/Stomping it!
                if (IsHostileInPlayerCircleAction(rdram, cand, realPl))
                    continue;
                const uint32_t cp = ReadU32(rdram, cand + 0xf0u);
                if (!ValidRdram(cp, 12u))
                    continue;
                const float cx = ReadF32(rdram, cp + 0u);
                const float cz = ReadF32(rdram, cp + 8u);
                const float dPlSq = (cx - plX) * (cx - plX) + (cz - plZ) * (cz - plZ);
                if (dPlSq > 32.0f * 32.0f)
                    continue;
                float score = std::hypot(cx - emX, cz - emZ);
                if (recentHitValid && cand == g_vexLastHitEnemy)
                    score *= 0.45f; // Strong focus-fire bias toward Vex's target!
                if (score < bestScore)
                {
                    bestScore = score;
                    bestEnemy = cand;
                }
            }

            float tgtX = plX, tgtY = plY, tgtZ = plZ, tgtYaw = plYaw;
            float distToFlank = 0.0f;
            if (bestEnemy != 0u)
            {
                const uint32_t tp = ReadU32(rdram, bestEnemy + 0xf0u);
                tgtX = ReadF32(rdram, tp + 0u);
                tgtY = ReadF32(rdram, tp + 4u);
                tgtZ = ReadF32(rdram, tp + 8u);
                tgtYaw = ReadF32(rdram, bestEnemy + 0x104u);
            }
            else
            {
                // Calm Loyal Flank Escort formation when no hostile enemies are in range:
                // Walk cleanly to Vex's flank, then hold proud ready stance (never swing/fireball at empty air!).
                int allySlot = (g_allyDemonCount > 1 && g_allyDemons[1].objAddr == emAddr) ? 1 : 0;
                const float side = (allySlot == 0) ? 2.4f : -2.4f;
                tgtX = plX + std::cos(plYaw) * side - std::sin(plYaw) * 1.4f;
                tgtZ = plZ - std::sin(plYaw) * side - std::cos(plYaw) * 1.4f;
                distToFlank = std::hypot(tgtX - emX, tgtZ - emZ);
            }

            const float distToTarget = std::hypot(tgtX - emX, tgtZ - emZ);

            // Keep overhead red Enemy HP bar permanently hidden on Allied Demons (func_0028EDD0 @ 0x28ee38!)
            // AND prevent endless teleport-spamming while unlocking aggressive close-range melee combos!
            if (ValidRdram(emAddr, 0x1770u))
            {
                rdram[emAddr + 0x616u] = 1u; // Hide overhead red Enemy HP bar!
                if (bestEnemy != 0u)
                {
                    // Unlock berserk attack permission (0x20f4cc: em+0x1760 > 0 forces rank 0!)
                    WriteF32(rdram, emAddr + 0x1760u, 90.0f);
                    // Unlock func_00262AA8 (0x263114..0x263154) relentless Demon melee cadence:
                    //   - em+0x16ec = 1: anger/frenzy flag (bypasses global cooldown #2 + authentic 1.5x Demon power!)
                    //   - em+0x16d0 |= 0x200000: enable close-range attack-permission bit!
                    //   - em+0x16dc <= 14: cap per-ally attack cooldown to ~0.47s so Allies aggressively tear into hostiles!
                    WriteU32(rdram, emAddr + 0x16ecu, 1u);
                    if (distToTarget < 7.0f)
                    {
                        WriteU32(rdram, emAddr + 0x16d0u, ReadU32(rdram, emAddr + 0x16d0u) | 0x00200000u);
                        if (ReadI32(rdram, emAddr + 0x16dcu) > 14)
                            WriteU32(rdram, emAddr + 0x16dcu, 14u);
                    }
                    // Only pad 0x5f4 when still chasing (>3.2m) so close-range melee attacks fire freely!
                    if (distToTarget > 3.2f && ReadI32(rdram, emAddr + 0x5f4u) < 90)
                        WriteU32(rdram, emAddr + 0x5f4u, 150u);
                }
                else
                {
                    if (ReadI32(rdram, emAddr + 0x5f4u) < 180)
                        WriteU32(rdram, emAddr + 0x5f4u, 240u);
                }
                if (ReadU8(rdram, emAddr + 0x2f4u) == 0u && ReadU8(rdram, emAddr + 0x2f5u) == 0x12u && distToTarget < 13.0f)
                {
                    rdram[emAddr + 0x2f5u] = (distToTarget < 3.0f) ? 0x00u : 0x06u;
                    rdram[emAddr + 0x2f6u] = 0u;
                    rdram[emAddr + 0x2f7u] = 0u;
                }
                // In calm escort mode (no hostiles in 32m), prevent allies from throwing attacks at empty flank air
                if (bestEnemy == 0u && distToFlank < 3.5f &&
                    ReadU8(rdram, emAddr + 0x2f4u) == 0u && ReadU8(rdram, emAddr + 0x2f5u) >= 0x07u)
                {
                    rdram[emAddr + 0x2f5u] = 0x00u;
                    rdram[emAddr + 0x2f6u] = 0u;
                    rdram[emAddr + 0x2f7u] = 0u;
                }
            }

            // Build 100%-valid Shadow-Target cPl proxy inside Protected DLC Partition
            // CRITICAL (binary-verified SLUS_215.03):
            //   - Sync m_mtx (+0x80..0xbf, esp. +0xb0), m_pos (+0xf0), AND m_prevPos (+0x630 read by func_0012A578!)
            //     so predicted target pos (em+0x1690) and squared distance (em+0x618) equal exact target pos/dist²
            //     even when Vex stands 25m away!
            //   - Point proxy m_rot.y (+0x104) straight at the Ally when attacking a hostile so func_00262AA8's
            //     Lv1/Lv2 anti-backstab cone check (0x263524..0x263630) NEVER blocks Allies flanking behind enemies!
            std::memcpy(rdram + g_allyProxyAddr, rdram + realPl, 0x1700u);
            if (bestEnemy != 0u)
                std::memcpy(rdram + g_allyProxyAddr + 0x80u, rdram + bestEnemy + 0x80u, 0x40u);
            const uint32_t proxyPosAddr = g_allyProxyAddr + 0x1740u;
            WriteF32(rdram, proxyPosAddr + 0u, tgtX);
            WriteF32(rdram, proxyPosAddr + 4u, tgtY);
            WriteF32(rdram, proxyPosAddr + 8u, tgtZ);
            WriteF32(rdram, proxyPosAddr + 12u, 1.0f);
            WriteF32(rdram, g_allyProxyAddr + 0xb0u, tgtX);
            WriteF32(rdram, g_allyProxyAddr + 0xb4u, tgtY);
            WriteF32(rdram, g_allyProxyAddr + 0xb8u, tgtZ);
            WriteF32(rdram, g_allyProxyAddr + 0x630u, tgtX);
            WriteF32(rdram, g_allyProxyAddr + 0x634u, tgtY);
            WriteF32(rdram, g_allyProxyAddr + 0x638u, tgtZ);
            WriteF32(rdram, g_allyProxyAddr + 0x63cu, 1.0f);
            WriteU32(rdram, g_allyProxyAddr + 0xf0u, proxyPosAddr);
            WriteF32(rdram, g_allyProxyAddr + 0x100u, 0.0f);
            WriteF32(rdram, g_allyProxyAddr + 0x104u,
                     (bestEnemy != 0u) ? std::atan2(emX - tgtX, emZ - tgtZ) : tgtYaw);
            WriteF32(rdram, g_allyProxyAddr + 0x108u, 0.0f);
            WriteF32(rdram, g_allyProxyAddr + 0x550u, 0.0f);
            WriteF32(rdram, g_allyProxyAddr + 0x554u, 0.0f);
            WriteF32(rdram, g_allyProxyAddr + 0x558u, 0.0f);
            WriteF32(rdram, g_allyProxyAddr + 0x55cu, 0.0f);
            // Set catch-invincibility timer > 0 on Ally's shadow target so Allied Demons stick to their
            // claw combos & fireballs instead of triggering player-only SetCatchedByEnemy grabs on hostiles!
            WriteF32(rdram, g_allyProxyAddr + 0x54cu, 5.0f);
            WriteU32(rdram, g_allyProxyAddr + 0x640u, 0u);
            WriteU32(rdram, g_allyProxyAddr + 0x694u, 0u);
            rdram[g_allyProxyAddr + 0x2f4u] = 0u;
            rdram[g_allyProxyAddr + 0x2f5u] = 0u;
            rdram[g_allyProxyAddr + 0x2f6u] = 0u;
            rdram[g_allyProxyAddr + 0x2f7u] = 0u;
            if (bestEnemy != 0u && ValidRdram(emAddr, 0x1770u))
            {
                WriteF32(rdram, emAddr + 0x1690u, tgtX);
                WriteF32(rdram, emAddr + 0x1694u, tgtY);
                WriteF32(rdram, emAddr + 0x1698u, tgtZ);
                WriteF32(rdram, emAddr + 0x618u, distToTarget * distToTarget);
            }

            const int16_t allyHpBefore = ReadI16(rdram, emAddr + 0x54au);

            struct ActiveAllyGuard
            {
                uint8_t *mem;
                uint32_t prev;
                bool clearGlobalCd;
                uint32_t savedCd510;
                uint32_t savedCd514;
                ActiveAllyGuard(uint8_t *m, uint32_t cur, bool hasTarget)
                    : mem(m), prev(g_activeAllyDemon),
                      clearGlobalCd(hasTarget && ValidRdram(kAddrEmManage, 0x520u)),
                      savedCd510(0u), savedCd514(0u)
                {
                    g_activeAllyDemon = cur;
                    if (clearGlobalCd)
                    {
                        // Temporarily clear global cEmManage attack cooldowns (+0x510/+0x514 checked at 0x263124..0x26313c)
                        // so Allies NEVER stall waiting on hostile attack timers (and never throttle hostiles either!).
                        savedCd510 = ReadU32(mem, kAddrEmManage + 0x510u);
                        savedCd514 = ReadU32(mem, kAddrEmManage + 0x514u);
                        WriteU32(mem, kAddrEmManage + 0x510u, 0u);
                        WriteU32(mem, kAddrEmManage + 0x514u, 0u);
                    }
                }
                ~ActiveAllyGuard()
                {
                    if (clearGlobalCd)
                    {
                        WriteU32(mem, kAddrEmManage + 0x510u, savedCd510);
                        WriteU32(mem, kAddrEmManage + 0x514u, savedCd514);
                    }
                    g_activeAllyDemon = prev;
                }
            } allyGuard(rdram, emAddr, bestEnemy != 0u);

            g_origEm00Move(rdram, ctx, runtime);

            const int16_t allyHpAfter = ReadI16(rdram, emAddr + 0x54au);
            if (allyHpAfter < allyHpBefore)
            {
                const uint32_t tk = ReadU32(rdram, emAddr + 0x698u);
                const uint32_t atk = ValidRdram(tk, 0x50u) ? ReadU32(rdram, tk + 0x34u) : 0u;
                const uint32_t pwr = ValidRdram(tk, 0x50u) ? ReadU32(rdram, tk + 0x4cu) : 0u;
                static uint32_t s_allyDmgLogs = 0u;
                if (s_allyDmgLogs < 50u)
                {
                    ++s_allyDmgLogs;
                    std::fprintf(stderr,
                                 "[char-mod] vex-brawl HIT: ALLY-TAKES-DMG em=0x%08x hp %d -> %d by HOSTILE(0x%08x pwr=%u)\n",
                                 emAddr, static_cast<int>(allyHpBefore), static_cast<int>(allyHpAfter), atk, pwr);
                    std::fflush(stderr);
                }
            }

            // Post-Move guards: re-assert hidden HP bar, cancel mid-brawl teleport spam, & keep calm escort!
            if (ValidRdram(emAddr, 0x620u))
            {
                rdram[emAddr + 0x616u] = 1u;
                const uint8_t postF4 = ReadU8(rdram, emAddr + 0x2f4u);
                const uint8_t postF5 = ReadU8(rdram, emAddr + 0x2f5u);
                if (postF4 == 0u && postF5 == 0x12u && distToTarget < 13.0f)
                {
                    rdram[emAddr + 0x2f5u] = (distToTarget < 3.0f) ? 0x00u : 0x06u;
                    rdram[emAddr + 0x2f6u] = 0u;
                    rdram[emAddr + 0x2f7u] = 0u;
                }
                else if (bestEnemy == 0u && distToFlank < 3.5f && postF4 == 0u && postF5 >= 0x07u)
                {
                    rdram[emAddr + 0x2f5u] = 0x00u;
                    rdram[emAddr + 0x2f6u] = 0u;
                    rdram[emAddr + 0x2f7u] = 0u;
                }
            }
        }

        void HookGetplayer(uint8_t *rdram, void *ctx, void *runtime)
        {
            if (g_getplayerOverrideObj != 0u)
            {
                WriteCtxU32(ctx, kCtxV0, g_getplayerOverrideObj);
                WriteCtxPc(ctx, ReadCtxU32(ctx, kCtxRa));
                return;
            }
            if ((g_activeAllyDemon != 0u || g_hostileTargetsAlly) && g_allyProxyAddr != 0u)
            {
                WriteCtxU32(ctx, kCtxV0, g_allyProxyAddr);
                WriteCtxPc(ctx, ReadCtxU32(ctx, kCtxRa));
                return;
            }
            g_origGetplayer(rdram, ctx, runtime);
        }

        void HookCreateObj(uint8_t *rdram, void *ctx, void *runtime)
        {
            // Tracks any child projectile / fireball / shockwave object (e.g. cOmbe 0x03be) spawned
            // by an Allied Demon during HookEm00Move or EntryEm so its delayed Move/DamageSetTeam calls
            // flip cleanly to team=0 (shredding hostile enemies and NEVER hitting Vex!).
            const bool fromAlly = (g_activeAllyDemon != 0u || g_inSummonEntryEm > 0);
            g_origCreateObj(rdram, ctx, runtime);
            if (fromAlly)
            {
                const uint32_t childObj = ReadCtxU32(ctx, kCtxV0);
                if (childObj != 0u && ValidRdram(childObj, 0x100u) && !IsAllyDemon(childObj))
                {
                    TrackAllyChildObj(childObj);
                }
            }
        }

        void HookCreateDamageGive(uint8_t *rdram, void *ctx, void *runtime)
        {
            // cDamageManage_CreateDamageGive(a0=mgr, a1=team, a2=owner)
            // CRITICAL (verified from SLUS_215.03 0x1fd908, 0x207b04, 0x1ba524):
            //   Player cPl uses team=0 (layers 1/2), enemies & demon projectiles use team=1/2/3!
            const uint32_t team = ReadCtxU32(ctx, kCtxA1);
            const uint32_t owner = ReadCtxU32(ctx, kCtxA2);
            const bool isAllyOwned = (g_inSummonEntryEm > 0 || g_activeAllyDemon != 0u || IsAllyOrAllyChild(owner));
            if (isAllyOwned && team != 0u && team != 4u)
            {
                WriteCtxU32(ctx, kCtxA1, 0u); // Flip Enemy/Hazard team (1/2/3) -> Player Ally team (0)!
                if (g_allyDamageLogCount < 20u)
                {
                    ++g_allyDamageLogCount;
                    std::fprintf(stderr, "[char-mod] vex-ally DamageGive FLIPPED: team %u -> 0 (owner=0x%08x inEntry=%d)\n",
                                 team, owner, g_inSummonEntryEm);
                    std::fflush(stderr);
                }
            }
            g_origCreateDamageGive(rdram, ctx, runtime);
            if (isAllyOwned)
            {
                const uint32_t slot = ReadCtxU32(ctx, kCtxV0);
                const uint32_t realPl = ReadU32(rdram, kAddrPlayerPtr);
                if (ValidRdram(slot, 0x40u) && realPl != 0u)
                    WriteU32(rdram, slot + 0x38u, realPl); // Built-in m_ignoreObj (0x1fd018): 100% immune to Vex!
            }
        }

        void HookCreateDamageTake(uint8_t *rdram, void *ctx, void *runtime)
        {
            // cDamageManage_CreateDamageTake(a0=mgr, a1=owner, a2=team)
            const uint32_t owner = ReadCtxU32(ctx, kCtxA1);
            const uint32_t team = ReadCtxU32(ctx, kCtxA2);
            if (team != 0u && team != 4u && (g_inSummonEntryEm > 0 || g_activeAllyDemon != 0u || IsAllyOrAllyChild(owner)))
            {
                WriteCtxU32(ctx, kCtxA2, 0u); // Flip hurtbox team -> Player Ally team (0): immune to Vex, hit by enemies!
                if (g_allyDamageLogCount < 20u)
                {
                    ++g_allyDamageLogCount;
                    std::fprintf(stderr, "[char-mod] vex-ally DamageTake FLIPPED: team %u -> 0 (owner=0x%08x inEntry=%d)\n",
                                 team, owner, g_inSummonEntryEm);
                    std::fflush(stderr);
                }
            }
            g_origCreateDamageTake(rdram, ctx, runtime);
        }

        void HookDamageSetTeam(uint8_t *rdram, void *ctx, void *runtime)
        {
            // cDamage::setTeam_0x1fd988(a0=slot, a1=team) — catches ALL delayed team resets on Ally Demons AND
            // Ally-spawned projectiles/shockwaves (e.g. cOmbe @ 0x1ba524..0x1bb144)!
            const uint32_t slot = ReadCtxU32(ctx, kCtxA0);
            const uint32_t team = ReadCtxU32(ctx, kCtxA1);
            const uint32_t owner = ValidRdram(slot, 0x38u) ? ReadU32(rdram, slot + 0x30u) : 0u;
            const bool isAllyOwned = (g_inSummonEntryEm > 0 || g_activeAllyDemon != 0u || IsAllyOrAllyChild(owner));
            if (isAllyOwned && team != 0u && team != 4u)
            {
                WriteCtxU32(ctx, kCtxA1, 0u);
                if (g_allyDamageLogCount < 24u)
                {
                    ++g_allyDamageLogCount;
                    std::fprintf(stderr, "[char-mod] vex-ally DamageSetTeam FLIPPED: team %u -> 0 (owner=0x%08x child=%d)\n",
                                 team, owner, IsAllyChildObj(owner) ? 1 : 0);
                    std::fflush(stderr);
                }
            }
            g_origDamageSetTeam(rdram, ctx, runtime);
            if (isAllyOwned && ValidRdram(slot, 0x4cu) && ReadU8(rdram, slot + 0x49u) == 1u)
            {
                const uint32_t realPl = ReadU32(rdram, kAddrPlayerPtr);
                if (realPl != 0u)
                    WriteU32(rdram, slot + 0x38u, realPl);
            }
        }

        void HookDamageGiveCheck(uint8_t *rdram, void *ctx, void *runtime)
        {
            CheckAndHandleSaveStateLoad(rdram);
            // Belt-and-suspenders friendly-fire ironclad guard on func_001FCF20 (cDamageGive::CheckHit)!
            // Runs whenever ANY Allied Demon OR Ally/Vex fireball projectile is active (even with 0 Allies!).
            // Ensures ANY active cDamageGive owned by an Allied Demon or Vex/Ally fireball ALWAYS has:
            //   1) m_ignoreObj (slot+0x38) == realPlayerPtr -> 0x1fd01c mathematically skips Vex!
            //   2) team == 0 -> hits hostile enemies (team=1), NEVER hits Vex or Allied Demons!
            //   3) Balanced punchy power: customPwr for Vex's cOmbe fireballs (28..38), >= 16 for Allies!
            if (g_allyDemonCount > 0 || g_allyChildActiveCount > 0)
            {
                const uint32_t give = ReadCtxU32(ctx, kCtxA0);
                if (ValidRdram(give, 0x50u))
                {
                    const uint32_t owner = ReadU32(rdram, give + 0x30u);
                    const AllyChildEntry *child = FindAllyChildObj(owner);
                    if (child != nullptr || IsAllyDemon(owner))
                    {
                        const uint32_t realPl = ReadU32(rdram, kAddrPlayerPtr);
                        if (realPl != 0u)
                            WriteU32(rdram, give + 0x38u, realPl);
                        const uint8_t team = ReadU8(rdram, give + 0x48u);
                        if (team != 0u && team != 4u && g_origDamageSetTeam)
                        {
                            CallGuestFn(g_origDamageSetTeam, kFnDamageSetTeam, rdram, ctx, runtime, give, 0u);
                        }
                        if (child != nullptr && child->isVexFireball && child->customPwr > 0u)
                        {
                            WriteU32(rdram, give + 0x4cu, child->customPwr);
                        }
                        else
                        {
                            const uint32_t curPwr = ReadU32(rdram, give + 0x4cu);
                            if (curPwr > 0u && curPwr < 16u)
                                WriteU32(rdram, give + 0x4cu, 16u);
                        }
                    }
                }
            }
            g_origDamageGiveCheck(rdram, ctx, runtime);
        }

        void HookIsTargetValid(uint8_t *rdram, void *ctx, void *runtime)
        {
            const uint32_t tgt = ReadCtxU32(ctx, kCtxA1);
            if (tgt != 0u && IsAllyDemon(tgt))
            {
                WriteCtxU32(ctx, kCtxV0, 0u);
                WriteCtxPc(ctx, ReadCtxU32(ctx, kCtxRa));
                return;
            }
            ScopedHideAlliesFromEmList hideAllies(rdram);
            g_origIsTargetValid(rdram, ctx, runtime);
        }

        void HookGetTargetNear(uint8_t *rdram, void *ctx, void *runtime)
        {
            ScopedHideAlliesFromEmList hideAllies(rdram);
            g_origGetTargetNear(rdram, ctx, runtime);
        }

        void HookGetTargetInCone(uint8_t *rdram, void *ctx, void *runtime)
        {
            // Primary combat auto-aim / punch homing / camera lock-on targeter (0x00291010, 37 callers!).
            // Hiding Allied Demons here guarantees Vex's strikes & special actions NEVER magnetize onto Allies!
            ScopedHideAlliesFromEmList hideAllies(rdram);
            g_origGetTargetInCone(rdram, ctx, runtime);
        }

        void HookGetTargetInRadius(uint8_t *rdram, void *ctx, void *runtime)
        {
            // Contextual grab/stomp/special-action target search (0x00291b90) — never lock onto Allies!
            ScopedHideAlliesFromEmList hideAllies(rdram);
            g_origGetTargetInRadius(rdram, ctx, runtime);
        }

        void HookCountEmNearerPlayer(uint8_t *rdram, void *ctx, void *runtime)
        {
            // cEmManage_countEmNearerPlayer_0x2917f8 -> sets em+0x16d8 attack-slot rank (at Lv1/2, rank>=1 is passive!).
            // Without this hook, the target itself sits at dist 0.00m in cEmManage so Allies ALWAYS got rank>=1 and
            // stayed passive! Returning 0 unlocks relentless Ally attacks AND hostile counter-attacks at ALL Levels!
            if (g_activeAllyDemon != 0u || g_hostileTargetsAlly)
            {
                WriteCtxU32(ctx, kCtxV0, 0u);
                WriteCtxPc(ctx, ReadCtxU32(ctx, kCtxRa));
                return;
            }
            ScopedHideAlliesFromEmList hideAllies(rdram);
            g_origCountEmNearerPlayer(rdram, ctx, runtime);
        }

        void HookIsEnemyAlive(uint8_t *rdram, void *ctx, void *runtime)
        {
            ScopedHideAlliesFromEmList hideAllies(rdram);
            g_origIsEnemyAlive(rdram, ctx, runtime);
        }

        void HookCountLiveByKind(uint8_t *rdram, void *ctx, void *runtime)
        {
            // Stops non-demon human thugs (0x24b970..0x24b9c0 & 17 callers) from cowering/freezing when allies spawn!
            ScopedHideAlliesFromEmList hideAllies(rdram);
            g_origCountLiveByKind(rdram, ctx, runtime);
        }

        void HookDarkWorldUpdate(uint8_t *rdram, void *ctx, void *runtime)
        {
            // Hides Allied Demons from func_00291D48 so summoning allies NEVER darkens the daytime sky or spawns dark fog!
            // Real hostile Enemy Demons are unaffected and still trigger Dark World authentically!
            ScopedHideAlliesFromEmList hideAllies(rdram);
            g_origDarkWorldUpdate(rdram, ctx, runtime);
        }

        void HookRegisterMiddleBossBar(uint8_t *rdram, void *ctx, void *runtime)
        {
            // Prevents Allied Demons from registering a red Enemy Boss HP bar at the top of the screen!
            const uint32_t em = ReadCtxU32(ctx, kCtxA1);
            if (g_inSummonEntryEm > 0 || IsAllyDemon(em))
            {
                WriteCtxPc(ctx, ReadCtxU32(ctx, kCtxRa));
                return;
            }
            g_origRegisterMiddleBossBar(rdram, ctx, runtime);
        }

        void HookCkEnemyActiveNear(uint8_t *rdram, void *ctx, void *runtime)
        {
            ScopedHideAlliesFromEmList hideAllies(rdram);
            g_origCkEnemyActiveNear(rdram, ctx, runtime);
        }

        void HookScenarioMove(uint8_t *rdram, void *ctx, void *runtime)
        {
            // Persist-hide Allies so even after cTaskWork_step throws EeDispatcherTransfer to switch
            // into a stage's own PS2 EE coroutine thread (r405::ctrlEmSet/checkGateOpen/chekcEmNum etc.),
            // Allied Demons stay hidden from cEmManage+0x500/+0x508 across ALL 80 stages!
            HideAlliesFromEmList(rdram);
            g_origScenarioMove(rdram, ctx, runtime);
        }

        void HookRoomMove(uint8_t *rdram, void *ctx, void *runtime)
        {
            HideAlliesFromEmList(rdram);
            g_origRoomMove(rdram, ctx, runtime);
        }

        void HookTaskWorkStep(uint8_t *rdram, void *ctx, void *runtime)
        {
            HideAlliesFromEmList(rdram);
            g_origTaskWorkStep(rdram, ctx, runtime);
        }

        void HookTransFrame(uint8_t *rdram, void *ctx, void *runtime)
        {
            // Restore Allies into cEmManage+0x500/+0x508 once Move_0x30eee8 & all scenario coroutines
            // finish for this frame so VSync / Quick Save always observes a 100% pristine enemy list!
            RestoreAlliesToEmList(rdram);
            g_origTransFrame(rdram, ctx, runtime);
        }

        void HookColiseumCountLive(uint8_t *rdram, void *ctx, void *runtime)
        {
            ScopedHideAlliesFromEmList hideAllies(rdram);
            g_origColiseumCountLive(rdram, ctx, runtime);
        }

        void HookEmManageGetEm(uint8_t *rdram, void *ctx, void *runtime)
        {
            ScopedHideAlliesFromEmList hideAllies(rdram);
            g_origEmManageGetEm(rdram, ctx, runtime);
        }

        void HookEmManageCountKind(uint8_t *rdram, void *ctx, void *runtime)
        {
            ScopedHideAlliesFromEmList hideAllies(rdram);
            g_origEmManageCountKind(rdram, ctx, runtime);
        }

        void HookEmManageCkEmNear(uint8_t *rdram, void *ctx, void *runtime)
        {
            ScopedHideAlliesFromEmList hideAllies(rdram);
            g_origEmManageCkEmNear(rdram, ctx, runtime);
        }

        void HookEmManageReleaseAll(uint8_t *rdram, void *ctx, void *runtime)
        {
            CheckAndHandleSaveStateLoad(rdram);
            // Restore any enclosing hide scope (e.g. cScenario_move -> cutscene/room reset) BEFORE
            // dismissing allies so IsEmInManageList finds them and releases them cleanly!
            RestoreActiveAllyHideScope();
            // Release all live Allied Demons under ScopedAllyReleaseGuard BEFORE clearing tracking
            // so cEmManage_ReleaseEm never saves them into cEmSetParam's dynamic demon respawn slots!
            if (g_allyDemonCount > 0)
                DismissAllAllyDemons(rdram, ctx, runtime, false);
            ResetSummonerTransientState(false);
            g_origEmManageReleaseAll(rdram, ctx, runtime);
            g_dyingAllyAddrs.fill(0u);
        }

        void HookEmSetParamRoomInit(uint8_t *rdram, void *ctx, void *runtime)
        {
            CheckAndHandleSaveStateLoad(rdram);
            RestoreActiveAllyHideScope();
            // Release any live Allied Demons BEFORE clearing tracking so they can never be
            // orphaned into hostile enemy demons if resetRoom runs without ReleaseEmAll!
            if (g_allyDemonCount > 0)
                DismissAllAllyDemons(rdram, ctx, runtime, false);
            ResetSummonerTransientState(false);
            g_origEmSetParamRoomInit(rdram, ctx, runtime);
            g_dyingAllyAddrs.fill(0u);
        }

        void HookEmSetParamSaveDemon(uint8_t *rdram, void *ctx, void *runtime)
        {
            // Prevents cEmManage_ReleaseEm -> func_002956F0 from storing dismissed/expired/cutscene-cleared
            // Allied Demons into cEmSetParam's 2 dynamic-demon respawn slots (0x00586ac0[0..1]), which
            // otherwise respawn them as HOSTILE enemies with their exact saved HP when a cutscene ends!
            // Vanilla hostile Enemy Demons pass through untouched.
            const uint32_t em = ReadCtxU32(ctx, kCtxA1);
            const bool wasDyingAlly = (em != 0u) && ConsumeDyingAllyAddr(em);
            if (g_inAllyReleaseEm > 0 || (em != 0u && IsAllyDemon(em)) || wasDyingAlly)
            {
                if (g_allySaveSkipLogCount < 24u)
                {
                    ++g_allySaveSkipLogCount;
                    const int16_t hp = (em != 0u && ValidRdram(em, 0x550u)) ? ReadI16(rdram, em + 0x54au) : 0;
                    std::fprintf(stderr,
                                 "[char-mod] vex-summon: skipped cEmSetParam dynamic demon save for ally em=0x%08x hp=%d (guard=%d dying=%d)\n",
                                 em, static_cast<int>(hp), g_inAllyReleaseEm, wasDyingAlly ? 1 : 0);
                    std::fflush(stderr);
                }
                WriteCtxPc(ctx, ReadCtxU32(ctx, kCtxRa));
                return;
            }
            g_origEmSetParamSaveDemon(rdram, ctx, runtime);
        }

        void HookSndBgmFadeOutAll(uint8_t *rdram, void *ctx, void *runtime)
        {
            // cSnd_BgmFadeOutAll(a0=cSnd, a1=bankId, a2=exceptTrackNo, f12=fadeSec)
            // Purge duplicate/unstarted queued nodes before fading out so cutscenes (e.g. Event 0x3b)
            // never drain stale queued Demon Battle BGM (trackNo=1 / lbn=15083) bursts before real audio!
            const int32_t bankId = static_cast<int32_t>(ReadCtxU32(ctx, kCtxA1));
            const int32_t exceptTrack = static_cast<int32_t>(ReadCtxU32(ctx, kCtxA2));
            SanitizeSndBgmNodeList(rdram, ctx, runtime, "fadeout-all", true, bankId, exceptTrack);
            g_origSndBgmFadeOutAll(rdram, ctx, runtime);
        }

        void HookEm00HitReaction(uint8_t *rdram, void *ctx, void *runtime)
        {
            const uint32_t em = ReadCtxU32(ctx, kCtxA0);
            const bool isVexMode = (g_desiredModel.load(std::memory_order_relaxed) == static_cast<int>(CharacterModel::Summoner));
            const int16_t hpBefore = (em != 0u && ValidRdram(em, 0x560u)) ? ReadI16(rdram, em + 0x54au) : 0;
            const bool isAllyVictim = IsAllyDemon(em);

            if (isVexMode && em != 0u && !isAllyVictim && IsHostileEnemyTarget(rdram, em))
            {
                const int64_t now = NowMonoMs();
                g_vexLastHitEnemy = em;
                g_vexLastHitMs = now;

                // Real Native PS2 Fire Launch Hit & Demon-Arm Crit Fireball Explosions right on impact!
                if (now < g_vexFireHitUntilMs && ValidRdram(em, 0x100u))
                {
                    const uint32_t ep = ReadU32(rdram, em + 0xf0u);
                    if (ValidRdram(ep, 12u))
                    {
                        const float ex = ReadF32(rdram, ep + 0u);
                        const float ey = ReadF32(rdram, ep + 4u);
                        const float ez = ReadF32(rdram, ep + 8u);
                        if (g_vexFireHitIsLauncher)
                        {
                            // Full Demon-style Fire Launch Hit: Fireball Explosion + Crisp Flame Ignition Burst!
                            SpawnFireVfxAt(rdram, ctx, runtime, ex, ey + 0.85f, ez, 0u, 0x40u, 0.90f);
                            SpawnFireVfxAt(rdram, ctx, runtime, ex, ey + 1.05f, ez, 0u, 0x4fu, 1.00f);
                        }
                        else
                        {
                            // Demon-Arm Crit / Finisher Impact Flame Burst!
                            SpawnFireVfxAt(rdram, ctx, runtime, ex, ey + 0.90f, ez, 0u, 0x4fu, 0.95f);
                        }
                    }
                    g_vexFireHitUntilMs = 0; // Fire once per strike impact!
                }
            }

            g_origEm00HitReaction(rdram, ctx, runtime);

            if (isVexMode && em != 0u && g_allyDemonCount > 0 && ValidRdram(em, 0x560u))
            {
                const int16_t hpAfter = ReadI16(rdram, em + 0x54au);
                static uint32_t s_combatHitLogCount = 0u;
                if (hpAfter != hpBefore && s_combatHitLogCount < 40u)
                {
                    ++s_combatHitLogCount;
                    std::fprintf(stderr,
                                 "[char-mod] vex-brawl HIT: %s em=0x%08x(id=0x%04x) hp %d -> %d\n",
                                 isAllyVictim ? "ALLY-TAKES-DMG" : "HOSTILE-TAKES-DMG",
                                 em, ReadU16(rdram, em + 0x2feu),
                                 static_cast<int>(hpBefore), static_cast<int>(hpAfter));
                    std::fflush(stderr);
                }
            }
        }

        void HookSetPlCatched(uint8_t *rdram, void *ctx, void *runtime)
        {
            if (g_activeAllyDemon != 0u || g_hostileTargetsAlly)
            {
                WriteCtxPc(ctx, ReadCtxU32(ctx, kCtxRa));
                return;
            }
            g_origSetPlCatched(rdram, ctx, runtime);
        }

        void HookCkPlCatched(uint8_t *rdram, void *ctx, void *runtime)
        {
            // cEmManage_CkPlCatched_0x293100:
            //   1) Allied Demons ALWAYS see 0 (not caught!) — returning 1 tells cEm00 AI "stop attacking,
            //      player is held!", which froze Allies passively! Allies are already prevented from
            //      player-grabbing hostiles by g_allyProxyAddr+0x54c = 5.0f and HookPlSetCatched.
            //   2) Hostile enemies targeting an Allied Demon check ONLY whether THAT Ally is actively held
            //      right now (never during post-grab cooldown, so hostiles keep fighting immediately!).
            if (g_activeAllyDemon != 0u)
            {
                WriteCtxU32(ctx, kCtxV0, 0u);
                WriteCtxPc(ctx, ReadCtxU32(ctx, kCtxRa));
                return;
            }
            if (g_hostileTargetsAlly && !g_hostileHoldingAlly && g_hostileTargetAllyAddr != 0u)
            {
                const AllyDemon *ad = FindAllyDemonEntry(g_hostileTargetAllyAddr);
                const bool allyCurrentlyHeld = (ad != nullptr && ad->grabbedByEm != 0u);
                WriteCtxU32(ctx, kCtxV0, allyCurrentlyHeld ? 1u : 0u);
                WriteCtxPc(ctx, ReadCtxU32(ctx, kCtxRa));
                return;
            }
            g_origCkPlCatched(rdram, ctx, runtime);
        }

        void HookCanStartGrab(uint8_t *rdram, void *ctx, void *runtime)
        {
            // func_00270D00_0x270d00(a0=em): enemy grab-approach (emF5=0x4b) eligibility check.
            // Native check enforces a very strict |em.y - pl.y| < 0.10m tolerance; allow up to 0.65m
            // when a hostile enemy considers grabbing a free Allied Demon on stairs/combat lunges.
            const uint32_t em = ReadCtxU32(ctx, kCtxA0);
            g_origCanStartGrab(rdram, ctx, runtime);
            if (!g_hostileTargetsAlly || g_hostileTargetAllyAddr == 0u || ReadCtxU32(ctx, kCtxV0) != 0u)
                return;
            const bool inCutscene = (ReadU32(rdram, 0x00747a84u) & 0x20000000u) != 0u;
            if (inCutscene || !ValidRdram(em, 0x570u))
                return;
            const uint32_t kind = ReadU32(rdram, em + 0x564u);
            if (kind == 0x221u || kind == 0x222u || kind == 0x242u)
                return;
            const int64_t now = NowMonoMs();
            const AllyDemon *ad = FindAllyDemonEntry(g_hostileTargetAllyAddr);
            if (!ad || ad->grabbedByEm != 0u || now < ad->grabCooldownUntilMs ||
                !ValidRdram(ad->objAddr, 0x570u) || ReadI16(rdram, ad->objAddr + 0x54au) <= 0)
                return;
            const uint32_t ep = ReadU32(rdram, em + 0xf0u);
            const uint32_t ap = ReadU32(rdram, ad->objAddr + 0xf0u);
            if (ValidRdram(ep, 12u) && ValidRdram(ap, 12u))
            {
                const float dy = std::fabs(ReadF32(rdram, ep + 4u) - ReadF32(rdram, ap + 4u));
                if (dy < 0.65f)
                    WriteCtxU32(ctx, kCtxV0, 1u);
            }
        }

        void HookCanGrabTarget(uint8_t *rdram, void *ctx, void *runtime)
        {
            // func_00270DB0_0x270db0(a0=em): universal enemy grab-connect check called by func_00234D30,
            // cEm00_stepChargePlayer_0x239b88, func_00243FA0, etc. right before cPl::SetCatchedByEnemy!
            // Fixes enemies running into Allied Demons "like a wall" when:
            //   1) Global player-busy bit (0x00747a2c & 0x08) is set while Vex is mid-special/Roulette.
            //   2) Demon solid-body collision pushes the grabber slightly outside the tight player-sized
            //      local grab box (e.g. |localX| > 0.40m, |dy| > 0.50m, or localZ ~ 1.55m..2.05m).
            if (!g_hostileTargetsAlly || g_hostileTargetAllyAddr == 0u || g_allyProxyAddr == 0u)
            {
                g_origCanGrabTarget(rdram, ctx, runtime);
                return;
            }
            const bool inCutscene = (ReadU32(rdram, 0x00747a84u) & 0x20000000u) != 0u;
            const int64_t now = NowMonoMs();
            const AllyDemon *ad = FindAllyDemonEntry(g_hostileTargetAllyAddr);
            if (inCutscene || !ad || ad->grabbedByEm != 0u || now < ad->grabCooldownUntilMs ||
                !ValidRdram(ad->objAddr, 0x570u) ||
                (ReadU32(rdram, ad->objAddr + 0x250u) & 0x80000000u) != 0u ||
                ReadI16(rdram, ad->objAddr + 0x54au) <= 0)
            {
                WriteCtxU32(ctx, kCtxV0, 0u);
                WriteCtxPc(ctx, ReadCtxU32(ctx, kCtxRa));
                return;
            }

            const uint32_t em = ReadCtxU32(ctx, kCtxA0);
            WriteF32(rdram, g_allyProxyAddr + 0x54cu, 0.0f);
            const uint8_t saved747a2c = rdram[0x00747a2cu];
            if (saved747a2c & 0x08u)
                rdram[0x00747a2cu] = static_cast<uint8_t>(saved747a2c & ~0x08u);

            g_origCanGrabTarget(rdram, ctx, runtime);

            if (saved747a2c & 0x08u)
                rdram[0x00747a2cu] = saved747a2c;

            if (ReadCtxU32(ctx, kCtxV0) != 0u)
                return;

            // Native box test returned 0: check generous Demon-body local-space contact cone so solid
            // cEm-vs-cEm pushback never turns an Allied Demon into an ungrabbable wall!
            if (!ValidRdram(em, 0x570u))
                return;
            const uint32_t ep = ReadU32(rdram, em + 0xf0u);
            const uint32_t ap = ReadU32(rdram, ad->objAddr + 0xf0u);
            if (!ValidRdram(ep, 12u) || !ValidRdram(ap, 12u))
                return;
            const float dx = ReadF32(rdram, ap + 0u) - ReadF32(rdram, ep + 0u);
            const float dy = ReadF32(rdram, ap + 4u) - ReadF32(rdram, ep + 4u);
            const float dz = ReadF32(rdram, ap + 8u) - ReadF32(rdram, ep + 8u);
            const float distXZ = std::hypot(dx, dz);
            const float yaw = ReadF32(rdram, em + 0x104u);
            const float s = std::sin(yaw);
            const float c = std::cos(yaw);
            const float localX = dx * c - dz * s;
            const float localZ = dx * s + dz * c;
            if (distXZ <= 2.35f && localZ >= -0.40f && localZ <= 2.35f &&
                std::fabs(localX) <= 1.25f && std::fabs(dy) <= 1.15f)
            {
                // Replicate func_00270DB0's exact success side-effects (L3501..L3679):
                // set em+0x54c = 30.0f and deactivate grabber's solid collision so the hold connects cleanly!
                WriteF32(rdram, em + 0x54cu, 30.0f);
                SetObjCollisionSolidActive(rdram, ctx, runtime, em, false);
                WriteCtxU32(ctx, kCtxV0, 1u);
                if (g_allyGrabDiagLogCount < 24u)
                {
                    ++g_allyGrabDiagLogCount;
                    std::fprintf(stderr,
                                 "[char-mod] vex-brawl GRAB-ASSIST: em=0x%08x(id=0x%04x f5=%u) -> ally=0x%08x dist=%.2f local=(%.2f,%.2f,%.2f)\n",
                                 em, ReadU16(rdram, em + 0x2feu), ReadU8(rdram, em + 0x2f5u),
                                 ad->objAddr, distXZ, localX, dy, localZ);
                    std::fflush(stderr);
                }
            }
            else if (distXZ <= 3.0f && g_allyGrabDiagLogCount < 24u)
            {
                ++g_allyGrabDiagLogCount;
                std::fprintf(stderr,
                             "[char-mod] vex-brawl GRAB-MISS: em=0x%08x(id=0x%04x f5=%u) -> ally=0x%08x dist=%.2f local=(%.2f,%.2f,%.2f) fl2c=0x%02x\n",
                             em, ReadU16(rdram, em + 0x2feu), ReadU8(rdram, em + 0x2f5u),
                             ad->objAddr, distXZ, localX, dy, localZ, static_cast<unsigned>(saved747a2c));
                std::fflush(stderr);
            }
        }

        void HookPlSetCatched(uint8_t *rdram, void *ctx, void *runtime)
        {
            // cPl::SetCatchedByEnemy_0x129718(a0=pl, a1=grabberEm, a2=catchType)
            //   1) NEVER let an Allied Demon (g_activeAllyDemon != 0) or non-hostile proxy call fall through
            //      to g_origPlSetCatched (which would set cEmManage+0x53c=2 and freeze enemies/grab air!).
            //   2) When a hostile enemy lands a grab/catch ("spin-the-stick" hold, ct=0..27 or 40..41) on an
            //      Allied Demon via g_allyProxyAddr, snap the Ally to that catchType's EXACT SLUS_215.03 grip
            //      offset & play the paired victim MOT (or clean grip-snapped fallback if that variant lacks it!).
            const uint32_t plArg = ReadCtxU32(ctx, kCtxA0);
            const uint32_t grabberEm = ReadCtxU32(ctx, kCtxA1);
            const uint32_t catchType = ReadCtxU32(ctx, kCtxA2);
            if (g_activeAllyDemon != 0u || (g_allyProxyAddr != 0u && plArg == g_allyProxyAddr && !g_hostileTargetsAlly))
            {
                if (grabberEm != 0u)
                    ReleaseGrabberFromHold(rdram, grabberEm, 0u);
                WriteCtxPc(ctx, ReadCtxU32(ctx, kCtxRa));
                return;
            }
            if (!g_hostileTargetsAlly || g_allyProxyAddr == 0u || plArg != g_allyProxyAddr ||
                g_hostileTargetAllyAddr == 0u)
            {
                g_origPlSetCatched(rdram, ctx, runtime);
                return;
            }

            // Ignore player-initiated Circle-grab codes (ct=28..39 -> 2f4=0, 2f5=0x38..0x43) on proxy!
            if (catchType >= 28u && catchType <= 39u)
            {
                WriteCtxPc(ctx, ReadCtxU32(ctx, kCtxRa));
                return;
            }

            const int64_t now = NowMonoMs();
            AllyDemon *ad = FindAllyDemonEntry(g_hostileTargetAllyAddr);
            if (ad != nullptr && grabberEm != 0u && ValidRdram(grabberEm, 0x570u) &&
                ValidRdram(ad->objAddr, 0x570u) &&
                ad->grabbedByEm == 0u && now >= ad->grabCooldownUntilMs &&
                ReadI16(rdram, ad->objAddr + 0x54au) > 0)
            {
                const CatchPairInfo cpi = LookupCatchPairInfo(catchType);
                const uint8_t catchF4 = 1u;
                const uint8_t catchF5 = cpi.plCatchF5;
                const uint32_t gp = ReadU32(rdram, grabberEm + 0xf0u);
                const float groundY = ValidRdram(gp, 12u) ? ReadF32(rdram, gp + 4u) : 0.0f;

                ad->grabbedByEm = grabberEm;
                ad->grabStartMs = now;
                ad->grabUntilMs = now + 3500; // Natural paired animation ends earlier; 3.5s safety cap!
                ad->grabNextDmgMs = now + 650;
                ad->grabLastSeqHitMs = 0;
                ad->grabberStartHp = ReadI16(rdram, grabberEm + 0x54au);
                ad->grabCatchType = catchType;
                ad->grabberStartF5 = ReadU8(rdram, grabberEm + 0x2f5u);
                ad->grabCatchF4 = catchF4;
                ad->grabCatchF5 = catchF5;
                ad->grabProxyF6 = 1u;
                ad->grabPhase = 0u;
                ad->grabFacingMode = cpi.mode;
                ad->grabFlinchStep = 0u;
                ad->grabStartMotIdx = cpi.startMot;
                ad->grabLoopMotIdx = cpi.loopMot;
                ad->grabFinishMotIdx = cpi.finishMot;
                ad->grabEscapeMotIdx = cpi.escapeMot;
                ad->grabLocalX = cpi.lx;
                ad->grabLocalZ = cpi.lz;
                ad->grabYawOff = cpi.yawOff;
                ad->grabGroundY = groundY;
                ad->grabSavedSpeed = ReadF32(rdram, ad->objAddr + 0x5a8u);
                ad->grabAnimStarted = false;
                ad->grabFallbackHold = false;

                // Disable solid collision on BOTH grabber & caught Ally so neither pushes the other away!
                SetObjCollisionSolidActive(rdram, ctx, runtime, grabberEm, false);
                SetObjCollisionSolidActive(rdram, ctx, runtime, ad->objAddr, false);
                ad->solidDisabled = true;

                // Match grabber's playback speed immediately so both paired animations start frame-locked!
                const float grSpd = ReadF32(rdram, grabberEm + 0x5a8u);
                if (std::isfinite(grSpd) && grSpd > 0.05f && grSpd <= 2.5f)
                    WriteF32(rdram, ad->objAddr + 0x5a8u, grSpd);

                // 1) Snap caught Allied Demon using Capcom's EXACT SnapToGrabber (0x001299f0) with exact yawOff!
                SnapAllyToGrabberNative(rdram, ctx, runtime, ad->objAddr, grabberEm,
                                        cpi.lx, cpi.lz, cpi.mode, cpi.yawOff);

                // 2) Play ONLY the exact animation matching THIS catchType:
                //    - ct=16 / ct=40: Capcom's exact pl00.dat standing ground flinch (79/310/312) — NEVER floats!
                //    - All other catchTypes: grabberEm's EXACT cpi.startMot via 0x0023a300 (with f12=f13=0.0f).
                //      If this enemy variant's .dat lacks cpi.startMot, NEVER substitute an unrelated aerial lift
                //      (like mot=51)! Fall back cleanly to grounded pl00.dat flinch (79/310/312) pinned to grip!
                bool playedNativePair = false;
                if (!cpi.usesPl00Flinch && cpi.startMot >= 0)
                {
                    playedNativePair = PlayPairedCatchMot(rdram, ctx, runtime, grabberEm, ad->objAddr, cpi.startMot);
                }
                if (!playedNativePair)
                {
                    PlayPl00GroundFlinchOnAlly(rdram, ctx, runtime, ad->objAddr, 0u);
                }
                // Evaluate frame 0 of the new motion + solve full 3-step skeleton & 2-bone Leg IK immediately!
                if (g_fnIsMotEnd)
                    CallGuestFn(g_fnIsMotEnd, kFnIsMotEnd, rdram, ctx, runtime, ad->objAddr);
                RebuildAllySkeletonWithIK(rdram, ctx, runtime, ad->objAddr);
                ad->grabAnimStarted = true;
                ad->grabFallbackHold = !playedNativePair;

                // Mirror caught state & snapped position onto proxy so grabber runs its full paired sequence!
                rdram[g_allyProxyAddr + 0x2f4u] = catchF4;
                rdram[g_allyProxyAddr + 0x2f5u] = catchF5;
                rdram[g_allyProxyAddr + 0x2f6u] = 1u;
                rdram[g_allyProxyAddr + 0x2f7u] = 0u;
                WriteU32(rdram, g_allyProxyAddr + 0x694u, grabberEm);
                const uint32_t ap = ReadU32(rdram, ad->objAddr + 0xf0u);
                if (ValidRdram(ap, 12u))
                {
                    const float hx = ReadF32(rdram, ap + 0u);
                    const float hy = ReadF32(rdram, ap + 4u);
                    const float hz = ReadF32(rdram, ap + 8u);
                    const uint32_t proxyPosAddr = g_allyProxyAddr + 0x1740u;
                    WriteF32(rdram, proxyPosAddr + 0u, hx);
                    WriteF32(rdram, proxyPosAddr + 4u, hy);
                    WriteF32(rdram, proxyPosAddr + 8u, hz);
                    WriteF32(rdram, g_allyProxyAddr + 0xb0u, hx);
                    WriteF32(rdram, g_allyProxyAddr + 0xb4u, hy);
                    WriteF32(rdram, g_allyProxyAddr + 0xb8u, hz);
                    SpawnFireVfxAt(rdram, ctx, runtime, hx, hy + 0.95f, hz, 0u, 0x4fu, 0.58f);
                }

                // Initial catch impact damage (-12 HP, clamped >= 1 so the paired hold plays out unless fatal)
                const int16_t hpBefore = ReadI16(rdram, ad->objAddr + 0x54au);
                const int16_t hpAfter = static_cast<int16_t>(std::max<int>(hpBefore > 12 ? 1 : 0, static_cast<int>(hpBefore) - 12));
                WriteI16(rdram, ad->objAddr + 0x54au, hpAfter);
                if (g_allyGrabLogCount < 40u)
                {
                    ++g_allyGrabLogCount;
                    const char *modeTag = playedNativePair
                                              ? "NATIVE-PAIRED"
                                              : (cpi.usesPl00Flinch ? "PL00-GROUND-HOLD" : "GROUND-FLINCH");
                    std::fprintf(stderr,
                                 "[char-mod] vex-brawl GRAB: ALLY-CAUGHT (%s) ally=0x%08x by HOSTILE=0x%08x(id=0x%04x f5=%u) type=%u pl2f5=%u mot=%d/%d grip=(%.2f,%.2f yaw=%.2f) scale=%.2f/%.2f ik=%d hp=%d->%d\n",
                                 modeTag,
                                 ad->objAddr, grabberEm, ReadU16(rdram, grabberEm + 0x2feu),
                                 static_cast<unsigned>(ad->grabberStartF5), catchType,
                                 static_cast<unsigned>(catchF5),
                                 static_cast<int>(ad->grabStartMotIdx), static_cast<int>(ad->grabFinishMotIdx),
                                 cpi.lx, cpi.lz, cpi.yawOff,
                                 ReadF32(rdram, ad->objAddr + 0x110u), ReadF32(rdram, grabberEm + 0x110u),
                                 g_fnIkSolve ? 1 : 0,
                                 static_cast<int>(hpBefore), static_cast<int>(hpAfter));
                    std::fflush(stderr);
                }
            }
            else if (ad != nullptr && ad->grabbedByEm != grabberEm)
            {
                // Ally is on grab cooldown or already grabbed by someone else -> don't let this enemy hold empty air!
                ReleaseGrabberFromHold(rdram, grabberEm, 0u);
            }
            WriteCtxPc(ctx, ReadCtxU32(ctx, kCtxRa));
        }

        void HookRegisterCirclePrompt(uint8_t *rdram, void *ctx, void *runtime)
        {
            // RegisterCircleActionPrompt_0x1f7858:
            //   1) Allied Demons NEVER register Circle action prompts on Vex's HUD.
            //   2) When a hostile enemy is dizzy/downed while brawling an Allied Demon FAR from Vex
            //      (g_hostileRealDistToPl > 3.2m), suppress the remote Circle (Pummel/Suplex/Spank) popup!
            //      As soon as Vex walks within 3.2m, the Circle prompt pops up normally!
            if (g_activeAllyDemon != 0u || (g_hostileTargetsAlly && g_hostileRealDistToPl > 3.2f))
            {
                if (g_hostileTargetsAlly && g_circleBlockedLogCount < 16u)
                {
                    ++g_circleBlockedLogCount;
                    std::fprintf(stderr,
                                 "[char-mod] vex-circle BLOCKED remote prompt (hostile distToPl=%.1fm > 3.2m)\n",
                                 g_hostileRealDistToPl);
                    std::fflush(stderr);
                }
                WriteCtxPc(ctx, ReadCtxU32(ctx, kCtxRa));
                return;
            }
            g_origRegisterCirclePrompt(rdram, ctx, runtime);
        }

        void HookLoadSeWait(uint8_t *rdram, void *ctx, void *runtime)
        {
            if (g_inSummonEntryEm > 0)
            {
                WriteCtxPc(ctx, ReadCtxU32(ctx, kCtxRa));
                return;
            }
            g_origLoadSeWait(rdram, ctx, runtime);
        }

        // Universal cDataManager Slot-Pressure Rescue:
        // In tight-slot boss rooms (e.g. Stage 8-6 `r806.rel` Azel / Devil Hand, which only has
        // 2 cDataManager slots!), if Vex's pinned `em/em20.dat` (refCount == -100) is occupying the
        // last slot (including when loaded from an older save-state!), `cDataManager_findFreeSlot`
        // would return -1 and cause `CreateObj(0x0256)` to fail and skip the boss fight!
        // When `findFreeSlot` returns -1, evict our pinned `em/em20.dat` slot immediately and hand
        // that slot index straight back to the native game actor.
        void HookDataMgrFindFreeSlot(uint8_t *rdram, void *ctx, void *runtime)
        {
            const uint32_t dm = ReadCtxU32(ctx, kCtxA0);
            g_origDataMgrFindFreeSlot(rdram, ctx, runtime);
            const int32_t retSlot = static_cast<int32_t>(ReadCtxU32(ctx, kCtxV0));
            if (retSlot >= 0 || dm != kAddrDataManager || !ValidRdram(kAddrDataManager, 0x10u))
                return;

            const uint32_t slotsBase = ReadU32(rdram, kAddrDataManager + 0x08u);
            const int32_t slotCount = ReadI32(rdram, kAddrDataManager + 0x04u);
            if (!ValidRdram(slotsBase, 0x5cu) || slotCount <= 0 || slotCount > 256)
                return;

            if (g_inSummonEntryEm == 0 && g_allyDemonCount > 0)
                DismissAllAllyDemons(rdram, ctx, runtime, false);

            if (g_allyDemonCount == 0)
            {
                for (int i = slotCount - 1; i >= 0; --i)
                {
                    const uint32_t sp = slotsBase + static_cast<uint32_t>(i) * 0x5cu;
                    if (!ValidRdram(sp, 0x5cu))
                        continue;
                    const uint32_t objId = ReadU32(rdram, sp + 0x20u);
                    const int32_t refCnt = ReadI32(rdram, sp + 0x04u);
                    if (objId == kDemonObjIdEm20 && refCnt == -100)
                    {
                        std::memset(rdram + sp, 0, 0x5cu);
                        if (g_em20SlotPtr == sp)
                            g_em20SlotPtr = 0u;
                        g_em20LoadState = 0;
                        g_em20RetryAfterMs = NowMonoMs() + 3000;
                        UpdateSummonHudStatus();
                        WriteCtxU32(ctx, kCtxV0, static_cast<uint32_t>(i));
                        std::fprintf(stderr,
                                     "[char-mod] vex-summon: evicted pinned em/em20.dat from cDataManager slot=%d/%d @ 0x%08x for native actor\n",
                                     i, slotCount, sp);
                        std::fflush(stderr);
                        return;
                    }
                }
            }
        }

        // Guard cHeap_free against:
        //   1) Ever freeing our Protected DLC Partition, pinned em20.dat, or recolored Ally TM3s
        //   2) Double-frees or post-reset stale frees (Capcom's cHeap_free unconditionally executes
        //      `node->prev->gap += node->bsz + node->gap`, which inflates prev->gap past the heap's
        //      physical boundary and lets Heap 3 allocate straight over Heap 2 @ 0x011c0000!)
        void HookHeapFreeGuard(uint8_t *rdram, void *ctx, void *runtime)
        {
            const uint32_t heapPtr = ReadCtxU32(ctx, kCtxA0);
            const uint32_t ptr = ReadCtxU32(ctx, kCtxA1);
            if (heapPtr == 0u || ptr < 0x1020u || ptr >= kDlcPartitionBase ||
                (g_em20BufAddr != 0u && ptr == g_em20BufAddr) ||
                IsPinnedAllyTm3(ptr))
            {
                WriteCtxPc(ctx, ReadCtxU32(ctx, kCtxRa));
                return;
            }
            if (!g_heap2SpilledBlocks.empty())
                RemoveSpilledRecord(g_heap2SpilledBlocks, ptr);
            if (!g_heap3SpilledBlocks.empty())
                RemoveSpilledRecord(g_heap3SpilledBlocks, ptr);

            const uint32_t nodeAddr = ptr - 0x20u;
            bool isManagedHeap = false;
            if (ValidRdram(nodeAddr, 0x20u))
            {
                const uint32_t nodeOwner = ReadU32(rdram, nodeAddr);
                isManagedHeap = (nodeOwner == 0x00754200u || nodeOwner == 0x00754210u ||
                                 nodeOwner == kAddrHeap2Struct || nodeOwner == 0x00754230u);
                if (isManagedHeap && !IsBlockLiveInHeap(rdram, nodeOwner, ptr))
                {
                    // Stale/duplicate free: skip cHeap_free so prev->gap is NEVER inflated past heap end!
                    WriteCtxPc(ctx, ReadCtxU32(ctx, kCtxRa));
                    return;
                }
            }
            g_origHeapFreeHook(rdram, ctx, runtime);
            if (isManagedHeap && ValidRdram(nodeAddr, 0x10u))
            {
                WriteU32(rdram, nodeAddr + 0x04u, 0u);
                WriteU32(rdram, nodeAddr + 0x08u, 0u);
            }
        }

        // Hook cHeap_reset_0x2a94f0 (chaining cleanly to libgodhand's dll_slot_heap_reset!):
        //   1. On Heap 2 room reset (0x00754220):
        //      - Frees every still-live Heap-2-spilled block in Heap 3 / Heap 1 / Heap 0 (ZERO cross-room leaks!)
        //      - Clears stale g_em20BufAddr / g_allyTm3 if owned by Heap 2 (fixes unallocated Heap 2 reuse!)
        //      - Purges transient cutscene actors & summoner runtime state.
        //   2. On Heap 3 sub-UI reset (0x00754230, e.g. closing Pause/Shop menu @ 0x161590):
        //      - Frees any Heap-3-spilled blocks in Heap 1 / Heap 2.
        //      - If live Heap-2-spilled blocks (or pinned Ally TM3 / em20) currently sit in Heap 3,
        //        selectively cHeap_free ONLY the non-protected blocks in Heap 3 instead of wiping Heap 3!
        void HookHeapReset(uint8_t *rdram, void *ctx, void *runtime)
        {
            if (g_inHeapReset > 0)
            {
                g_origHeapReset(rdram, ctx, runtime);
                return;
            }
            struct ResetGuard { int &c; explicit ResetGuard(int &v) : c(v) { ++c; } ~ResetGuard() { --c; } } rg(g_inHeapReset);

            const uint32_t heapStruct = ReadCtxU32(ctx, kCtxA0);

            if (heapStruct == kAddrHeap2Struct)
            {
                uint32_t freedSpill = 0u;
                if (!g_heap2SpilledBlocks.empty() && g_origHeapFreeHook)
                {
                    std::vector<SpilledHeapBlock> toFree;
                    toFree.swap(g_heap2SpilledBlocks);
                    for (const auto &blk : toFree)
                    {
                        if (blk.ownerHeap != kAddrHeap2Struct &&
                            IsBlockLiveInHeap(rdram, blk.ownerHeap, blk.addr))
                        {
                            CallGuestFn(g_origHeapFreeHook, kFnHeapFree, rdram, ctx, runtime, blk.ownerHeap, blk.addr);
                            if (blk.addr >= 0x1020u && ValidRdram(blk.addr - 0x20u, 0x10u))
                            {
                                WriteU32(rdram, blk.addr - 0x20u + 0x04u, 0u);
                                WriteU32(rdram, blk.addr - 0x20u + 0x08u, 0u);
                            }
                            ++freedSpill;
                        }
                    }
                    SanitizeAndRepairHeap(rdram, 0x00754230u, "reset-h2-spill");
                    SanitizeAndRepairHeap(rdram, 0x00754210u, "reset-h2-spill");
                    SanitizeAndRepairHeap(rdram, 0x00754200u, "reset-h2-spill");
                }
                else
                {
                    g_heap2SpilledBlocks.clear();
                }

                // Also prune any Heap 3 spills that lived in Heap 2
                for (size_t i = 0; i < g_heap3SpilledBlocks.size();)
                {
                    if (g_heap3SpilledBlocks[i].ownerHeap == kAddrHeap2Struct)
                    {
                        g_heap3SpilledBlocks[i] = g_heap3SpilledBlocks.back();
                        g_heap3SpilledBlocks.pop_back();
                    }
                    else
                    {
                        ++i;
                    }
                }

                if (g_em20OwnerHeap == kAddrHeap2Struct)
                {
                    g_em20BufAddr = 0u;
                    g_em20OwnerHeap = 0u;
                    g_em20SlotPtr = 0u;
                    g_em20LoadState = 0;
                }
                for (int ti = 0; ti < 3; ++ti)
                {
                    if (g_allyTm3Heap[ti] == kAddrHeap2Struct)
                    {
                        g_allyTm3Addr[ti] = 0u;
                        g_allyTm3Size[ti] = 0u;
                        g_allyTm3Heap[ti] = 0u;
                    }
                }
                PurgeCutsceneActors();
                g_capeStates.clear();
                RestoreActiveAllyHideScope();
                ResetSummonerTransientState(true);
                g_fallbackBlocks.clear();
                g_heapSpillLogCount = 0u;

                if (freedSpill > 0u)
                {
                    std::fprintf(stderr,
                                 "[char-mod] heap-spill: reclaimed %u spilled Heap 2 block(s) on room reset\n",
                                 freedSpill);
                    std::fflush(stderr);
                }
                g_origHeapReset(rdram, ctx, runtime);
                return;
            }

            if (heapStruct == 0x00754230u)
            {
                // Reclaim any Heap 3 allocations that previously spilled out of Heap 3
                if (!g_heap3SpilledBlocks.empty() && g_origHeapFreeHook)
                {
                    std::vector<SpilledHeapBlock> toFree;
                    toFree.swap(g_heap3SpilledBlocks);
                    for (const auto &blk : toFree)
                    {
                        if (blk.ownerHeap != 0x00754230u &&
                            IsBlockLiveInHeap(rdram, blk.ownerHeap, blk.addr))
                        {
                            CallGuestFn(g_origHeapFreeHook, kFnHeapFree, rdram, ctx, runtime, blk.ownerHeap, blk.addr);
                            if (blk.addr >= 0x1020u && ValidRdram(blk.addr - 0x20u, 0x10u))
                            {
                                WriteU32(rdram, blk.addr - 0x20u + 0x04u, 0u);
                                WriteU32(rdram, blk.addr - 0x20u + 0x08u, 0u);
                            }
                        }
                    }
                    SanitizeAndRepairHeap(rdram, 0x00754210u, "reset-h3-spill");
                    SanitizeAndRepairHeap(rdram, kAddrHeap2Struct, "reset-h3-spill");
                    SanitizeAndRepairHeap(rdram, 0x00754200u, "reset-h3-spill");
                }
                else
                {
                    g_heap3SpilledBlocks.clear();
                }

                // Collect live RDRAM addresses of active enemies (cEmManage) and READY data slots
                // (cDataManager) that sit inside Heap 3 [0x01110000..0x011c0000) as a second
                // savestate-proof defense layer so HookHeapReset(Heap 3) can NEVER wipe a live enemy!
                std::vector<uint32_t> liveH3Refs;
                if (ValidRdram(kAddrEmManage, 0x510u))
                {
                    uint32_t emNode = ReadU32(rdram, kAddrEmManage + 0x500u);
                    for (int guard = 0; guard < 128 && ValidRdram(emNode, 0x14u); ++guard)
                    {
                        const uint32_t em = ReadU32(rdram, emNode + 0x08u);
                        if (em >= 0x01110000u && em < 0x011c0000u)
                            liveH3Refs.push_back(em);
                        const uint32_t nextNode = ReadU32(rdram, emNode + 0x04u);
                        if (nextNode == 0u || nextNode == emNode)
                            break;
                        emNode = nextNode;
                    }
                }
                if (ValidRdram(kAddrDataManager, 0x10u))
                {
                    const uint32_t slotsBase = ReadU32(rdram, kAddrDataManager + 0x08u);
                    if (ValidRdram(slotsBase, 64u * 0x5cu))
                    {
                        for (uint32_t si = 0; si < 64u; ++si)
                        {
                            const uint32_t sp = slotsBase + si * 0x5cu;
                            const uint32_t st = ReadU32(rdram, sp + 0x00u);
                            const uint32_t dp = ReadU32(rdram, sp + 0x10u);
                            if (st != 0u && dp >= 0x01110000u && dp < 0x011c0000u)
                                liveH3Refs.push_back(dp);
                        }
                    }
                }

                auto isLiveH3RefInBlock = [&](uint32_t userPtr, uint32_t bsz) -> bool {
                    if (liveH3Refs.empty() || bsz == 0u)
                        return false;
                    const uint32_t endPtr = userPtr + bsz;
                    for (uint32_t ref : liveH3Refs)
                        if (ref >= userPtr && ref < endPtr)
                            return true;
                    return false;
                };

                PruneDeadSpilledRecords(rdram, g_heap2SpilledBlocks);
                bool hasProtectedInHeap3 = !liveH3Refs.empty();
                for (const auto &blk : g_heap2SpilledBlocks)
                {
                    if (blk.ownerHeap == 0x00754230u)
                    {
                        hasProtectedInHeap3 = true;
                        break;
                    }
                }
                if (!hasProtectedInHeap3 && g_em20OwnerHeap == 0x00754230u && g_em20BufAddr != 0u &&
                    IsBlockLiveInHeap(rdram, 0x00754230u, g_em20BufAddr))
                    hasProtectedInHeap3 = true;
                if (!hasProtectedInHeap3)
                {
                    for (int ti = 0; ti < 3; ++ti)
                    {
                        if (g_allyTm3Heap[ti] == 0x00754230u && g_allyTm3Addr[ti] != 0u &&
                            IsBlockLiveInHeap(rdram, 0x00754230u, g_allyTm3Addr[ti]))
                        {
                            hasProtectedInHeap3 = true;
                            break;
                        }
                    }
                }

                if (hasProtectedInHeap3 && g_origHeapFreeHook && ValidRdram(0x00754230u, 16u))
                {
                    // Selective reset: free only non-protected blocks in Heap 3 so live Heap-2-spilled
                    // blocks, live enemies/DATs, & pinned Ally TM3s survive Pause/Shop UI teardown unharmed!
                    std::vector<uint32_t> uiBlocks;
                    const uint32_t head = ReadU32(rdram, 0x00754230u);
                    if (ValidRdram(head, 0x20u))
                    {
                        uint32_t node = ReadU32(rdram, head + 0x08u);
                        for (uint32_t i = 0; i < 4096u && ValidRdram(node, 0x20u); ++i)
                        {
                            const uint32_t next = ReadU32(rdram, node + 0x08u);
                            const uint32_t bsz = ReadU32(rdram, node + 0x10u);
                            const uint32_t userPtr = node + 0x20u;
                            const uint32_t userSize = (bsz > 0x20u) ? (bsz - 0x20u) : 0u;
                            if (!IsSpilledRecord(g_heap2SpilledBlocks, userPtr) &&
                                !isLiveH3RefInBlock(userPtr, userSize) &&
                                !(g_em20BufAddr != 0u && userPtr == g_em20BufAddr) &&
                                !IsPinnedAllyTm3(userPtr))
                            {
                                uiBlocks.push_back(userPtr);
                            }
                            if (next == 0u || next == node)
                                break;
                            node = next;
                        }
                    }
                    for (uint32_t p : uiBlocks)
                    {
                        if (IsBlockLiveInHeap(rdram, 0x00754230u, p))
                        {
                            CallGuestFn(g_origHeapFreeHook, kFnHeapFree, rdram, ctx, runtime, 0x00754230u, p);
                            if (p >= 0x1020u && ValidRdram(p - 0x20u, 0x10u))
                            {
                                WriteU32(rdram, p - 0x20u + 0x04u, 0u);
                                WriteU32(rdram, p - 0x20u + 0x08u, 0u);
                            }
                        }
                    }
                    SanitizeAndRepairHeap(rdram, 0x00754230u, "reset-h3-sel");
                    WriteCtxPc(ctx, ReadCtxU32(ctx, kCtxRa));
                    return;
                }
            }

            if (g_em20OwnerHeap != 0u && heapStruct == g_em20OwnerHeap)
            {
                g_em20BufAddr = 0u;
                g_em20OwnerHeap = 0u;
            }
            for (int ti = 0; ti < 3; ++ti)
            {
                if (g_allyTm3Heap[ti] != 0u && heapStruct == g_allyTm3Heap[ti])
                {
                    g_allyTm3Addr[ti] = 0u;
                    g_allyTm3Size[ti] = 0u;
                    g_allyTm3Heap[ti] = 0u;
                }
            }
            g_origHeapReset(rdram, ctx, runtime);
        }

        // Universal Heap 2 Smart-Watermark + OOM Spill (fixes heavy rooms/cutscenes like Stage 3-1
        // Five Little Devils `r301.rel` + `Event.rel`, where carving our 1.0 MB Protected DLC Partition
        // from Heap 2 would otherwise exhaust Heap 2 at 0x01efb000 and crash `cObjManage::move`!).
        //
        // How it works (100% native Capcom cHeap semantics — cHeap_free at 0x2a9680 ignores $a0 and
        // unlinks `ptr - 0x20` directly from its true owner heap!):
        //   1. Fast path (95%+ of allocations): when Heap 2 has >= reqSize + 1.0 MB free, allocate
        //      directly in Heap 2 with zero spill overhead.
        //   2. Smart-Watermark Spill: when Heap 2 enters its last 1.0 MB (`m2 < needGap + 1 MB`)
        //      for medium/large allocations (>= 16 KB, or any size when m2 < 256 KB), route to
        //      Heap 3 (704 KB free) / Heap 1 (keeping 192 KB CRI ADX headroom) / Heap 0 (small),
        //      preserving Heap 2's contiguous 1.0 MB tail for huge single files!
        //   3. Universal OOM Spill: if Heap 2 actually returns NULL (`v0 == 0`), retry across
        //      Heap 3 -> Heap 1 (64 KB headroom) -> Heap 0 -> emergency eviction of our unreferenced
        //      pinned `em/em20.dat` (1.24 MB!) -> Heap 1 last-resort before ever returning NULL!
        //   4. Every spilled block is tracked in `g_heap2SpilledBlocks` and automatically freed on
        //      `cHeap_reset(Heap 2)` at room transition if not already freed by the game!
        void HookHeapAllocSpill(uint8_t *rdram, void *ctx, void *runtime)
        {
            const uint32_t reqHeap = ReadCtxU32(ctx, kCtxA0);
            const uint32_t reqSize = ReadCtxU32(ctx, kCtxA1);
            const uint32_t reqAlign = ReadCtxU32(ctx, kCtxA2);
            const uint32_t origRa = ReadCtxU32(ctx, kCtxRa);

            if (g_inHeapSpill > 0 || reqSize == 0u ||
                ReadCtxU32(ctx, kCtxPc) != kFnHeapAllocDirect ||
                (reqHeap != kAddrHeap2Struct && reqHeap != 0x00754230u))
            {
                g_origHeapAllocSpill(rdram, ctx, runtime);
                return;
            }
            // Honor Capcom's intentional heap lock bit (0x00080000) verbatim!
            if ((ReadU32(rdram, kAddrHeapLockFlags) & 0x00080000u) != 0u)
            {
                g_origHeapAllocSpill(rdram, ctx, runtime);
                return;
            }

            struct SpillGuard { int &c; explicit SpillGuard(int &v) : c(v) { ++c; } ~SpillGuard() { --c; } } sg(g_inHeapSpill);

            const uint32_t alignPad = (reqAlign > 16u && reqAlign <= 0x4000u) ? reqAlign : 16u;
            const uint32_t needGap = reqSize + 0x20u + alignPad;

            // Wrap cHeap_allocFirstFit_0x2a9538 in ScopedAtomicGuestCall so its inner
            // eeCheckpointDue(32) loop NEVER yields mid-allocation (which otherwise
            // returns v0=0 early with pc=0x2a95b0 and tricks HookHeapAllocSpill into
            // re-entering on another heap while the EE scheduler preempts!).
            auto tryAllocOnHeap = [&](uint32_t targetHeap) -> uint32_t {
                WriteCtxU32(ctx, kCtxA0, targetHeap);
                WriteCtxU32(ctx, kCtxA1, reqSize);
                WriteCtxU32(ctx, kCtxA2, reqAlign);
                WriteCtxU32(ctx, kCtxRa, origRa);
                WriteCtxPc(ctx, kFnHeapAllocDirect);
                {
                    ScopedAtomicGuestCall atomicGuard(runtime);
                    g_origHeapAllocSpill(rdram, ctx, runtime);
                }
                return ReadCtxU32(ctx, kCtxV0);
            };

            if (reqHeap == kAddrHeap2Struct)
            {
                uint32_t n2 = 0, m2 = 0, t2 = 0;
                InspectHeapFree(rdram, kAddrHeap2Struct, n2, m2, t2);

                // Proactive spill decision:
                //  (a) During Allied Demon summon spawning if Heap 2 has < needGap + 8 KB
                //  (b) When Heap 2 enters its last 1.0 MB (our carved DLC partition delta!) and
                //      this is a >= 16 KB allocation (e.g. cutscene el00/el01/el02 .dat/model)
                //      OR Heap 2 is critically low (< 256 KB) -> preserve Heap 2's contiguous tail!
                //  (c) Vex Room-Load Em20 Headroom: when Vex (Summoner) is active and em/em20.dat
                //      (1.24 MB) is NOT yet mounted, start spilling eligible room assets once Heap 2
                //      drops below 4.0 MB (4 KB..480 KB) and down to 128 B..480 KB below 2.25 MB so
                //      heavy stages like Stage 6-1 Dark Mountains (r600.rel, which does ~555 KB of
                //      < 8 KB allocs below 1.8 MB) keep ~1.5 MB contiguous free in Heap 2 for
                //      em/em20.dat while strictly preserving 224 KB in Heap 3 (Pause/Shop UI),
                //      512 KB in Heap 1 (CRI ADX BGM/voices), and 4 KB in Heap 0!
                const bool summonTight = (g_inSummonEntryEm > 0 && m2 < needGap + 0x2000u);
                const bool vexNeedsEm20 =
                    (g_desiredModel.load(std::memory_order_relaxed) == static_cast<int>(CharacterModel::Summoner)) &&
                    (g_em20LoadState != 3);
                const bool needVexEm20Headroom =
                    vexNeedsEm20 &&
                    ((m2 < needGap + 0x400000u && reqSize >= 0x1000u && reqSize <= 0x78000u) ||
                     (m2 < needGap + 0x240000u && reqSize >= 0x80u && reqSize <= 0x78000u));
                const bool watermarkTight =
                    (m2 < needGap + 0x100000u) &&
                    ((reqSize >= 0x4000u && reqSize <= 0xA8000u) || m2 < 0x40000u);

                // (d) Anti-Fragmentation Guard: never let a tiny (<= 512 B) persistent room object
                //     slot into a narrow (< 4 KB) alignment pad immediately after a huge (>= 512 KB)
                //     cDataManager .dat block (e.g. the 0x60-byte pad between em/em56.dat and
                //     em/em20.dat in Stage 8-6 r806.rel!), which would otherwise split them so they
                //     cannot coalesce when unloaded for a cutscene!
                bool hitsHugeBlockPad = false;
                if (reqSize <= 0x200u && ValidRdram(kAddrHeap2Struct, 16u))
                {
                    uint32_t node = ReadU32(rdram, kAddrHeap2Struct);
                    const uint32_t effAlign =
                        (reqAlign >= 4u && (reqAlign & (reqAlign - 1u)) == 0u) ? reqAlign : 16u;
                    const uint32_t mask = ~(effAlign - 1u);
                    for (uint32_t i = 0; i < 4096u && ValidRdram(node, 0x20u); ++i)
                    {
                        const uint32_t gap = ReadU32(rdram, node + 0x0cu);
                        const uint32_t bsz = ReadU32(rdram, node + 0x10u);
                        const uint32_t next = ReadU32(rdram, node + 0x08u);
                        if (gap >= reqSize + 0x20u)
                        {
                            const uint32_t end = node + bsz;
                            const uint32_t userPtr = (end + 0x1fu + effAlign) & mask;
                            const uint32_t newNode = userPtr - 0x20u;
                            const uint32_t totalNeed = (reqSize + 0x20u) + (newNode - end);
                            if (gap >= totalNeed)
                            {
                                if (next != 0u && bsz >= 0x80000u && gap < 0x1000u)
                                    hitsHugeBlockPad = true;
                                break;
                            }
                        }
                        if (next == 0u || next == node)
                            break;
                        node = next;
                    }
                }

                if (summonTight || watermarkTight || needVexEm20Headroom || hitsHugeBlockPad)
                {
                    struct Cand { uint32_t heap; uint32_t reserve; uint32_t maxReq; };
                    // Prefer Heap 3 (keeping 224 KB Pause/Shop UI headroom during proactive spill),
                    // then Heap 1 ONLY if it keeps >= 512 KB contiguous CRI ADX headroom for BGM &
                    // streamed voices, then Heap 0 (up to 64 KB blocks, keeping 4 KB headroom).
                    const uint32_t h3Reserve = (m2 < 0x40000u) ? 0x4000u : 0x38000u;
                    const Cand cands[3] = {
                        {0x00754230u, h3Reserve, 0xB0000u},
                        {0x00754210u, 0x80000u,  0xB0000u},
                        {0x00754200u, 0x1000u,   0x10000u},
                    };
                    uint32_t pickedHeap = 0u;
                    for (const auto &c : cands)
                    {
                        if (reqSize > c.maxReq)
                            continue;
                        if (c.heap == 0x00754230u)
                            SanitizeAndRepairHeap(rdram, 0x00754230u, "spill-h3");
                        uint32_t na = 0, ma = 0, ta = 0;
                        InspectHeapFree(rdram, c.heap, na, ma, ta);
                        if (ma >= needGap + c.reserve)
                        {
                            pickedHeap = c.heap;
                            break;
                        }
                    }
                    if (pickedHeap != 0u)
                    {
                        const uint32_t ptr = tryAllocOnHeap(pickedHeap);
                        if (ptr != 0u)
                        {
                            g_heap2SpilledBlocks.push_back(SpilledHeapBlock{ptr, pickedHeap, reqSize});
                            if (g_heapSpillLogCount < 24u)
                            {
                                ++g_heapSpillLogCount;
                                std::fprintf(stderr,
                                             "[char-mod] heap-spill (watermark): Heap2(max=%u) -> 0x%08x ptr=0x%08x sz=%u (tracked=%zu)\n",
                                             m2, pickedHeap, ptr, reqSize, g_heap2SpilledBlocks.size());
                                std::fflush(stderr);
                            }
                            return;
                        }
                    }
                }

                // Normal Heap 2 allocation
                const uint32_t retPtr = tryAllocOnHeap(kAddrHeap2Struct);
                if (retPtr != 0u)
                    return;

                // TRUE HEAP 2 OOM RECOVERY! Heap 2 returned NULL — would crash without recovery!
                // Try every alternative heap in safety order: Heap 3 -> Heap 1 (512KB CRI ADX reserve!) -> Heap 0.
                struct OomCand { uint32_t heap; uint32_t reserve; };
                const OomCand oomCands[3] = {
                    {0x00754230u, 0x100u},
                    {0x00754210u, 0x80000u},
                    {0x00754200u, 0x200u},
                };
                for (const auto &c : oomCands)
                {
                    if (c.heap == 0x00754230u)
                        SanitizeAndRepairHeap(rdram, 0x00754230u, "oom-h3");
                    uint32_t na = 0, ma = 0, ta = 0;
                    InspectHeapFree(rdram, c.heap, na, ma, ta);
                    if (ma >= needGap + c.reserve)
                    {
                        const uint32_t ptr = tryAllocOnHeap(c.heap);
                        if (ptr != 0u)
                        {
                            g_heap2SpilledBlocks.push_back(SpilledHeapBlock{ptr, c.heap, reqSize});
                            if (g_heapSpillLogCount < 40u)
                            {
                                ++g_heapSpillLogCount;
                                std::fprintf(stderr,
                                             "[char-mod] heap-spill (OOM-RESCUE): Heap2(max=%u) -> 0x%08x ptr=0x%08x sz=%u (tracked=%zu)\n",
                                             m2, c.heap, ptr, reqSize, g_heap2SpilledBlocks.size());
                                std::fflush(stderr);
                            }
                            return;
                        }
                    }
                }

                // Emergency Reclamation: if we ourselves pinned `em/em20.dat` (1.24 MB!) in Heap 2
                // and NO Allied Demons or hostile enemies reference that slot (refCount == -100),
                // evict it cleanly to restore +1.24 MB to Heap 2 and retry!
                if (g_em20BufAddr != 0u && g_em20OwnerHeap == kAddrHeap2Struct &&
                    g_allyDemonCount == 0 && g_origHeapFreeHook &&
                    IsBlockLiveInHeap(rdram, kAddrHeap2Struct, g_em20BufAddr))
                {
                    bool slotSafeToEvict = true;
                    if (g_em20SlotPtr != 0u && ValidRdram(g_em20SlotPtr, 0x5cu))
                    {
                        const int32_t rc = ReadI32(rdram, g_em20SlotPtr + 0x04u);
                        const uint32_t dp = ReadU32(rdram, g_em20SlotPtr + 0x10u);
                        if (dp == g_em20BufAddr && rc != -100)
                            slotSafeToEvict = false;
                    }
                    if (slotSafeToEvict)
                    {
                        const uint32_t evictedBuf = g_em20BufAddr;
                        if (g_em20SlotPtr != 0u && ValidRdram(g_em20SlotPtr, 0x5cu) &&
                            ReadU32(rdram, g_em20SlotPtr + 0x10u) == evictedBuf)
                        {
                            std::memset(rdram + g_em20SlotPtr, 0, 0x5cu);
                        }
                        g_em20BufAddr = 0u;
                        g_em20OwnerHeap = 0u;
                        g_em20SlotPtr = 0u;
                        g_em20LoadState = 0;
                        g_em20RetryAfterMs = NowMonoMs() + 5000;
                        CallGuestFn(g_origHeapFreeHook, kFnHeapFree, rdram, ctx, runtime, kAddrHeap2Struct, evictedBuf);
                        std::fprintf(stderr,
                                     "[char-mod] heap-spill (EM20-EVICT): freed pinned em/em20.dat @ 0x%08x (+1.24MB to Heap2) for sz=%u\n",
                                     evictedBuf, reqSize);
                        std::fflush(stderr);
                        const uint32_t retryPtr = tryAllocOnHeap(kAddrHeap2Struct);
                        if (retryPtr != 0u)
                            return;
                    }
                }

                // Leave v0 = 0 and pc = origRa (never starve sound-only Heap 1 below 512 KB!)
                WriteCtxU32(ctx, kCtxV0, 0u);
                WriteCtxPc(ctx, origRa);
                return;
            }

            // Heap 3 (0x00754230, [0x01110000..0x011c0000)) Pause/Subscreen allocation:
            // ALWAYS repair Heap 3 gaps before allocating so a Pause Menu load (idsubscrmenu. +
            // orivia_tex) can NEVER allocate past 0x011c0000 into Heap 2's head / v4c30!
            SanitizeAndRepairHeap(rdram, 0x00754230u, "alloc-h3");
            const uint32_t h3Ptr = tryAllocOnHeap(0x00754230u);
            if (h3Ptr != 0u)
                return;

            // Heap 3 OOM rescue -> spill transiently into Heap 2 -> Heap 1 (keeping CRI ADX headroom;
            // immediately reclaimed by HookHeapReset(0x00754230) when the Pause/Shop menu closes!) ->
            // Heap 0 -> emergency eviction of unreferenced em/em20.dat if no allies are active.
            {
                struct H3OomCand { uint32_t heap; uint32_t reserve; };
                const H3OomCand h3Cands[4] = {
                    {kAddrHeap2Struct, 0x8000u},
                    {0x00754210u,      0x30000u}, // Heap 1 with 192 KB CRI ADX headroom
                    {0x00754210u,      0x10000u}, // Heap 1 fallback (64 KB headroom while paused)
                    {0x00754200u,      0x400u},   // Heap 0 for small UI blocks
                };
                for (const auto &c : h3Cands)
                {
                    uint32_t na = 0, ma = 0, ta = 0;
                    InspectHeapFree(rdram, c.heap, na, ma, ta);
                    if (ma >= needGap + c.reserve)
                    {
                        const uint32_t ptr = tryAllocOnHeap(c.heap);
                        if (ptr != 0u)
                        {
                            g_heap3SpilledBlocks.push_back(SpilledHeapBlock{ptr, c.heap, reqSize});
                            if (g_heapSpillLogCount < 40u)
                            {
                                ++g_heapSpillLogCount;
                                std::fprintf(stderr,
                                             "[char-mod] heap-spill (H3-PAUSE-RESCUE): Heap3 -> 0x%08x ptr=0x%08x sz=%u (tracked=%zu)\n",
                                             c.heap, ptr, reqSize, g_heap3SpilledBlocks.size());
                                std::fflush(stderr);
                            }
                            return;
                        }
                    }
                }

                // Last-resort Pause Menu rescue: evict unreferenced em/em20.dat (+1.24 MB to Heap 2)
                if (g_em20BufAddr != 0u && g_em20OwnerHeap == kAddrHeap2Struct &&
                    g_allyDemonCount == 0 && g_origHeapFreeHook &&
                    IsBlockLiveInHeap(rdram, kAddrHeap2Struct, g_em20BufAddr))
                {
                    bool slotSafeToEvict = true;
                    if (g_em20SlotPtr != 0u && ValidRdram(g_em20SlotPtr, 0x5cu))
                    {
                        const int32_t rc = ReadI32(rdram, g_em20SlotPtr + 0x04u);
                        const uint32_t dp = ReadU32(rdram, g_em20SlotPtr + 0x10u);
                        if (dp == g_em20BufAddr && rc != -100)
                            slotSafeToEvict = false;
                    }
                    if (slotSafeToEvict)
                    {
                        const uint32_t evictedBuf = g_em20BufAddr;
                        if (g_em20SlotPtr != 0u && ValidRdram(g_em20SlotPtr, 0x5cu) &&
                            ReadU32(rdram, g_em20SlotPtr + 0x10u) == evictedBuf)
                        {
                            std::memset(rdram + g_em20SlotPtr, 0, 0x5cu);
                        }
                        g_em20BufAddr = 0u;
                        g_em20OwnerHeap = 0u;
                        g_em20SlotPtr = 0u;
                        g_em20LoadState = 0;
                        g_em20RetryAfterMs = NowMonoMs() + 3000;
                        CallGuestFn(g_origHeapFreeHook, kFnHeapFree, rdram, ctx, runtime, kAddrHeap2Struct, evictedBuf);
                        const uint32_t ptr = tryAllocOnHeap(kAddrHeap2Struct);
                        if (ptr != 0u)
                        {
                            g_heap3SpilledBlocks.push_back(SpilledHeapBlock{ptr, kAddrHeap2Struct, reqSize});
                            return;
                        }
                    }
                }
            }
            WriteCtxU32(ctx, kCtxV0, 0u);
            WriteCtxPc(ctx, origRa);
        }

        // Preserve sector-aligned block sizes for large (>= 256 KB) Heap 2 cDvd files when
        // cDvd finishes reading and calls cHeap_shrink_0x2a9648 to shave off <= 4 KB of 2048-byte
        // DVD sector-rounding padding (e.g. em/em56.dat 0x444800 -> 0x444680, saving only 384 B).
        // Keeping the full sector-aligned block guarantees that unloading and reloading a huge
        // boss/enemy .dat across cutscenes ALWAYS fits back into its exact freed hole!
        void HookHeapShrink(uint8_t *rdram, void *ctx, void *runtime)
        {
            const uint32_t heapPtr = ReadCtxU32(ctx, kCtxA0);
            const uint32_t ptr = ReadCtxU32(ctx, kCtxA1);
            const uint32_t newSize = ReadCtxU32(ctx, kCtxA2);
            if (heapPtr == kAddrHeap2Struct && ptr >= 0x1020u && ptr < kDlcPartitionBase &&
                ValidRdram(ptr - 0x20u, 0x20u))
            {
                const uint32_t node = ptr - 0x20u;
                const uint32_t owner = ReadU32(rdram, node + 0x00u);
                const uint32_t oldBsz = ReadU32(rdram, node + 0x10u);
                const uint32_t newBsz = newSize + 0x20u;
                if (owner == kAddrHeap2Struct && oldBsz >= 0x40000u &&
                    oldBsz > newBsz && (oldBsz - newBsz) <= 0x1000u)
                {
                    WriteCtxU32(ctx, kCtxV0, ptr);
                    WriteCtxPc(ctx, ReadCtxU32(ctx, kCtxRa));
                    return;
                }
            }
            g_origHeapShrink(rdram, ctx, runtime);
        }

        // Universal cDvd_ReadAlloc_0x200cb0 OOM Rescue (fixes Stage 8-6 Azel em/em56.dat reload
        // after Cutscene 1 even on pre-existing save-states where a tiny room object already wedged
        // into the 0x60-byte alignment gap after em/em56.dat's shrunk 0x444680-byte buffer!):
        //   - Normal path (99.99%): calls g_origDvdReadAlloc with zero overhead.
        //   - ONLY when g_origDvdReadAlloc returns 0 (OOM) on a whole-file Heap 2 read:
        //     1. Reads exact unpadded bytes directly from _DATA.AFS inside the ISO (eliminating
        //        CRI ADXF's 2048-byte sector-rounding overrun so exact fileSize fits safely!).
        //     2. Allocates exact fileSize directly in Heap 2 (align 0x80 -> 0x40 -> 0x10),
        //        evicting any unreferenced pinned Vex em/em20.dat (rc == -100) first if needed.
        //     3. Copies exact fileSize bytes into RDRAM, writes *outPtrAddr = buf, and returns a
        //        synthetic non-zero handle that cDvd_getStatus_0x201098 reports as 0 (DONE)!
        void HookDvdReadAlloc(uint8_t *rdram, void *ctx, void *runtime)
        {
            const uint32_t pathPtr = ReadCtxU32(ctx, kCtxA1);
            const uint32_t outPtrAddr = ReadCtxU32(ctx, kCtxA2);
            const uint32_t heapPtr = ReadCtxU32(ctx, kCtxA3);
            const uint32_t customHandle = ReadCtxU32(ctx, kCtxT0);
            const uint32_t customBytes = ReadCtxU32(ctx, kCtxT1);
            const uint32_t seekSectors = ReadCtxU32(ctx, kCtxT2);
            const uint32_t origRa = ReadCtxU32(ctx, kCtxRa);

            char pathBuf[128] = {};
            if (ValidRdram(pathPtr, 1u))
            {
                size_t n = 0;
                while (n + 1 < sizeof(pathBuf) && ValidRdram(pathPtr + static_cast<uint32_t>(n), 1u))
                {
                    const char ch = static_cast<char>(rdram[pathPtr + n]);
                    pathBuf[n] = ch;
                    if (ch == '\0')
                        break;
                    ++n;
                }
                pathBuf[sizeof(pathBuf) - 1] = '\0';
            }

            g_origDvdReadAlloc(rdram, ctx, runtime);

            if (ReadCtxU32(ctx, kCtxPc) != origRa || ReadCtxU32(ctx, kCtxV0) != 0u ||
                heapPtr != kAddrHeap2Struct || customBytes != 0u || seekSectors != 0u ||
                pathBuf[0] == '\0' || !ValidRdram(outPtrAddr, 4u))
            {
                return;
            }

            SanitizeAndRepairHeap(rdram, kAddrHeap2Struct, "dvd-oom");

            {
                uint32_t n2 = 0, m2 = 0, t2 = 0;
                InspectHeapFree(rdram, kAddrHeap2Struct, n2, m2, t2);
                std::fprintf(stderr,
                             "[char-mod] dvd-oom-rescue: cDvd_ReadAlloc(\"%s\", heap=0x%08x) OOM (h2Nodes=%u h2Max=%u h2Tot=%u)\n",
                             pathBuf, heapPtr, n2, m2, t2);
                uint32_t node = ReadU32(rdram, kAddrHeap2Struct);
                int printed = 0;
                for (uint32_t i = 0; i < 4096u && ValidRdram(node, 0x20u); ++i)
                {
                    const uint32_t gap = ReadU32(rdram, node + 0x0cu);
                    const uint32_t bsz = ReadU32(rdram, node + 0x10u);
                    const uint32_t next = ReadU32(rdram, node + 0x08u);
                    if ((gap >= 0x40000u || (node >= 0x01650000u && node <= 0x01be6000u)) && printed < 20)
                    {
                        std::fprintf(stderr,
                                     "[char-mod]   h2 node=0x%08x bsz=0x%08x (%u) gap=0x%08x (%u) next=0x%08x\n",
                                     node, bsz, bsz, gap, gap, next);
                        ++printed;
                    }
                    if (next == 0u || next == node)
                        break;
                    node = next;
                }
                std::fflush(stderr);
            }

            std::vector<uint8_t> blob;
            if (!IsoModelReadAfsFile(pathBuf, blob) || blob.empty())
            {
                std::fprintf(stderr, "[char-mod] dvd-oom-rescue: ISO lookup failed for \"%s\"\n", pathBuf);
                std::fflush(stderr);
                return;
            }

            const uint32_t exactSize = static_cast<uint32_t>(blob.size());
            auto tryExactAlloc = [&]() -> uint32_t {
                const uint32_t aligns[3] = {0x80u, 0x40u, 0x10u};
                for (uint32_t al : aligns)
                {
                    if (!g_origHeapAllocSpill)
                        break;
                    const uint32_t p = CallGuestFn(g_origHeapAllocSpill, kFnHeapAllocDirect,
                                                   rdram, ctx, runtime, heapPtr, exactSize, al);
                    if (p != 0u && ValidRdram(p, exactSize))
                        return p;
                }
                return 0u;
            };

            uint32_t buf = tryExactAlloc();

            // If still OOM, evict any unreferenced pinned Vex em/em20.dat (refCount == -100) in
            // cDataManager (even when loaded from an older save-state!) and retry.
            if (buf == 0u && g_allyDemonCount == 0 && g_origHeapFreeHook && ValidRdram(kAddrDataManager, 0x10u))
            {
                const uint32_t slotsBase = ReadU32(rdram, kAddrDataManager + 0x08u);
                const int32_t slotCount = ReadI32(rdram, kAddrDataManager + 0x04u);
                if (ValidRdram(slotsBase, 0x5cu) && slotCount > 0 && slotCount <= 256)
                {
                    for (int i = slotCount - 1; i >= 0; --i)
                    {
                        const uint32_t sp = slotsBase + static_cast<uint32_t>(i) * 0x5cu;
                        if (!ValidRdram(sp, 0x5cu))
                            continue;
                        const int32_t rc = ReadI32(rdram, sp + 0x04u);
                        const uint32_t dp = ReadU32(rdram, sp + 0x10u);
                        const uint32_t oid = ReadU32(rdram, sp + 0x20u);
                        if (oid == kDemonObjIdEm20 && rc == -100 && dp != 0u &&
                            IsBlockLiveInHeap(rdram, kAddrHeap2Struct, dp))
                        {
                            std::memset(rdram + sp, 0, 0x5cu);
                            if (g_em20SlotPtr == sp) g_em20SlotPtr = 0u;
                            if (g_em20BufAddr == dp) { g_em20BufAddr = 0u; g_em20OwnerHeap = 0u; }
                            g_em20LoadState = 0;
                            g_em20RetryAfterMs = NowMonoMs() + 5000;
                            UpdateSummonHudStatus();
                            CallGuestFn(g_origHeapFreeHook, kFnHeapFree, rdram, ctx, runtime, kAddrHeap2Struct, dp);
                            if (dp >= 0x1020u && ValidRdram(dp - 0x20u, 0x10u))
                            {
                                WriteU32(rdram, dp - 0x20u + 0x04u, 0u);
                                WriteU32(rdram, dp - 0x20u + 0x08u, 0u);
                            }
                            std::fprintf(stderr,
                                         "[char-mod] dvd-oom-rescue: evicted pinned em/em20.dat slot=%d @ 0x%08x (+1.24MB) for \"%s\"\n",
                                         i, dp, pathBuf);
                            std::fflush(stderr);
                            buf = tryExactAlloc();
                            if (buf != 0u)
                                break;
                        }
                    }
                }
            }

            if (buf == 0u)
            {
                std::fprintf(stderr,
                             "[char-mod] dvd-oom-rescue: FAILED exact alloc (%u B) for \"%s\"\n",
                             exactSize, pathBuf);
                std::fflush(stderr);
                return;
            }

            std::memcpy(rdram + buf, blob.data(), exactSize);
            WriteU32(rdram, outPtrAddr, buf);

            static uint32_t s_rescueHandleSeq = 0u;
            s_rescueHandleSeq = (s_rescueHandleSeq % 0xfffeu) + 1u;
            const uint32_t handle = (customHandle != 0u) ? customHandle : (0x7fff0000u | s_rescueHandleSeq);
            WriteCtxU32(ctx, kCtxV0, handle);
            WriteCtxPc(ctx, origRa);
            std::fprintf(stderr,
                         "[char-mod] dvd-oom-rescue: LOADED \"%s\" directly from ISO -> ptr=0x%08x sz=%u B (handle=0x%08x)\n",
                         pathBuf, buf, exactSize, handle);
            std::fflush(stderr);
        }

        // Helper to resolve + optionally hook a PS2 guest address in g_fastDispatchTable
        PfnPs2GuestFunc LookupGuestFn(PfnPs2GuestFunc *table, uint32_t tableBase,
                                      uint32_t tableEnd, uint32_t tableCount, uint32_t addr)
        {
            if (!table || addr < tableBase || addr >= tableEnd)
                return nullptr;
            const uint32_t idx = (addr - tableBase) >> 2u;
            return (idx < tableCount) ? table[idx] : nullptr;
        }

        bool InstallOneHook(PfnPs2GuestFunc *table, uint32_t tableBase,
                            uint32_t tableEnd, uint32_t tableCount,
                            uint32_t addr, PfnPs2GuestFunc hookFn, PfnPs2GuestFunc &origOut)
        {
            if (!table || addr < tableBase || addr >= tableEnd)
                return false;
            const uint32_t idx = (addr - tableBase) >> 2u;
            if (idx >= tableCount || !table[idx])
                return false;
            if (table[idx] == hookFn)
                return true;
            origOut = table[idx];
            table[idx] = hookFn;
            return true;
        }
    } // namespace

    void StickmanModSetIsoPath(const char *path)
    {
        IsoModelSetIsoPath(path);
        const int cur = g_desiredModel.load(std::memory_order_acquire);
        if (cur > 0 && cur < static_cast<int>(CharacterModel::Count))
            IsoModelPreloadAsync(static_cast<CharacterModel>(cur));
    }

    void StickmanModSetMode(int mode)
    {
        const int clamped = std::clamp(mode, 0, static_cast<int>(CharacterModel::Count) - 1);
        g_desiredModel.store(clamped, std::memory_order_release);
        g_moveLogCount = 0;
        g_circleLogCount = 0;
        g_cutsceneLogCount = 0;
        g_godly_hand_manSlotLogCount = 0;
        if (clamped > 0)
            IsoModelPreloadAsync(static_cast<CharacterModel>(clamped));
        if (clamped == static_cast<int>(CharacterModel::Summoner))
            IsoModelGetEm20Dat(true);
        if (clamped == (-1))
        {
            SetCjBanner(1, 2200); // GROVE STREET!
            UpdateCjHudAtomics();
        }
        else
        {
            g_cj.fireHeld.store(false, std::memory_order_relaxed);
        }
        std::fprintf(stderr, "[char-mod] character selected: %s (id=%d, scale=%.2fx, moveset=%s)\n",
                     CharacterModelName(static_cast<CharacterModel>(clamped)),
                     clamped,
                     CharacterModelAuthenticScale(static_cast<CharacterModel>(clamped)),
                     g_movesetEnabled.load(std::memory_order_relaxed) ? "ON" : "OFF");
        std::fflush(stderr);
    }

    int StickmanModGetMode()
    {
        return g_desiredModel.load(std::memory_order_acquire);
    }

    void StickmanModSetMovesetEnabled(bool enabled)
    {
        g_movesetEnabled.store(enabled, std::memory_order_release);
        g_moveLogCount = 0;
        std::fprintf(stderr, "[char-mod] character moveset toggle: %s (active char=%s)\n",
                     enabled ? "ON" : "OFF",
                     CharacterModelName(static_cast<CharacterModel>(g_desiredModel.load(std::memory_order_relaxed))));
        std::fflush(stderr);
    }

    bool StickmanModGetMovesetEnabled()
    {
        return g_movesetEnabled.load(std::memory_order_acquire);
    }

    void StickmanModTriggerSummon(int action)
    {
        if (g_desiredModel.load(std::memory_order_acquire) != static_cast<int>(CharacterModel::Summoner))
            return;
        if (action == -1)
        {
            g_pendingSummonCmd.store(-1, std::memory_order_release);
        }
        else if (action >= 1 && action <= 3)
        {
            g_selectedSummonTier.store(action, std::memory_order_relaxed);
            g_pendingSummonCmd.store(action, std::memory_order_release);
        }
        else if (action == 0)
        {
            // Cycle tier 1 -> 2 -> 3 -> 1 and summon (or use selected tier)
            g_pendingSummonCmd.store(4, std::memory_order_release);
        }
        else if (action == 10)
        {
            // Cycle active tier without immediately summoning (used by R3 on gamepad)
            int next = g_selectedSummonTier.load(std::memory_order_relaxed) + 1;
            if (next > 3) next = 1;
            g_selectedSummonTier.store(next, std::memory_order_relaxed);
            UpdateSummonHudStatus();
        }
    }

    uint32_t StickmanModGetSummonStatus()
    {
        return g_summonHudPacked.load(std::memory_order_acquire);
    }

    void StickmanModCjSwitchWeapon(int modeOrDelta)
    {
        if (g_desiredModel.load(std::memory_order_acquire) != (-1))
            return;
        int cur = g_cj.weaponId.load(std::memory_order_relaxed);
        if (modeOrDelta == -1)
            cur = (cur + kCjWeaponCount - 1) % kCjWeaponCount;
        else if (modeOrDelta == -2)
            cur = (cur + 1) % kCjWeaponCount;
        else if (modeOrDelta >= 0 && modeOrDelta < kCjWeaponCount)
            cur = modeOrDelta;
        g_cj.weaponId.store(cur, std::memory_order_release);
        g_cj.reloadingUntilMs = 0;
        g_cj.recoilAmount = 0.0f;
        UpdateCjHudAtomics();
        std::fprintf(stderr, "[char-mod] cj-weapon switched -> slot %d\n", cur);
        std::fflush(stderr);
    }

    void StickmanModCjJump()
    {
        if (g_desiredModel.load(std::memory_order_acquire) != (-1))
            return;
        g_cj.pendingJumpMs.store(NowMonoMs(), std::memory_order_release);
    }

    void StickmanModCjFire(bool pressed)
    {
        if (g_desiredModel.load(std::memory_order_acquire) != (-1))
        {
            g_cj.fireHeld.store(false, std::memory_order_relaxed);
            return;
        }
        g_cj.fireHeld.store(pressed, std::memory_order_release);
        if (pressed)
            g_cj.pendingFireTap.store(true, std::memory_order_release);
    }

    void StickmanModCjReload()
    {
        if (g_desiredModel.load(std::memory_order_acquire) != (-1))
            return;
        g_cj.pendingReload.store(true, std::memory_order_release);
    }

    void StickmanModCjGetHudState(int outState[9])
    {
        if (!outState)
            return;
        for (int i = 0; i < 9; ++i)
            outState[i] = g_cj.hudState[i].load(std::memory_order_relaxed);
    }

    void StickmanModCjAim(bool active)
    {
        if (g_desiredModel.load(std::memory_order_acquire) != (-1))
        {
            g_cj.aimActive.store(false, std::memory_order_relaxed);
            return;
        }
        const int w = g_cj.weaponId.load(std::memory_order_relaxed);
        const bool eff = active && (w >= 2);
        g_cj.aimActive.store(eff, std::memory_order_release);
        if (!eff)
        {
            g_cj.lockedTargetEm = 0u;
            g_cj.hasLockedTarget = false;
            g_cj.curAimMotSlot = 0u;
        }
        std::fprintf(stderr, "[char-mod] cj-aim: %s (weapon=%d)\n", eff ? "ON" : "OFF", w);
        std::fflush(stderr);
    }

    void StickmanModCjCycleTarget()
    {
        if (g_desiredModel.load(std::memory_order_acquire) != (-1))
            return;
        if (g_cj.aimActive.load(std::memory_order_acquire))
            g_cj.pendingCycleTarget.store(true, std::memory_order_release);
    }

    void StickmanModCjGetAimState(int outAim[5])
    {
        if (!outAim)
            return;
        for (int i = 0; i < 5; ++i)
            outAim[i] = g_cj.aimState[i].load(std::memory_order_relaxed);
    }

    void StickmanModSetSaveStateLoadCountFn(PfnSaveStateLoadCount fn)
    {
        g_fnSaveStateLoadCount.store(fn, std::memory_order_release);
    }

    void StickmanModSetEeCheckpointPtrs(uint64_t *deferredPtr, uint64_t *budgetPtr)
    {
        g_eeDeferredPtr.store(deferredPtr, std::memory_order_release);
        g_eeDeferBudgetPtr.store(budgetPtr, std::memory_order_release);
    }

    int StickmanModInstallTableHooks(PfnPs2GuestFunc *table, uint32_t tableBase,
                                     uint32_t tableEnd, uint32_t tableCount)
    {
        if (!table || tableCount == 0 || tableEnd <= tableBase)
            return 0;

        g_dispatchTable = table;
        g_dispatchTableBase = tableBase;
        g_dispatchTableEnd = tableEnd;
        g_dispatchTableCount = tableCount;

        // Make the dispatch table writable for hook patching
        const long pageSzL = sysconf(_SC_PAGESIZE);
        const uintptr_t pageSz = pageSzL > 0 ? static_cast<uintptr_t>(pageSzL) : 4096u;
        const uintptr_t start = reinterpret_cast<uintptr_t>(table) & ~(pageSz - 1u);
        const uintptr_t end = (reinterpret_cast<uintptr_t>(table + tableCount) + pageSz - 1u) & ~(pageSz - 1u);
        mprotect(reinterpret_cast<void *>(start), end - start, PROT_READ | PROT_WRITE);

        // Resolve unhooked PS2 helper functions used during live mid-game hot-swap & lifecycle
        g_origStartSkill = LookupGuestFn(table, tableBase, tableEnd, tableCount, kFnStartSkill);
        g_fnRemoveMesh = LookupGuestFn(table, tableBase, tableEnd, tableCount, kFnRemoveMesh);
        g_fnAllocMeshSlot = LookupGuestFn(table, tableBase, tableEnd, tableCount, kFnAllocMeshSlot);
        g_fnBboxInit = LookupGuestFn(table, tableBase, tableEnd, tableCount, kFnBboxInit);
        g_fnBboxDtor = LookupGuestFn(table, tableBase, tableEnd, tableCount, kFnBboxDtor);
        g_fnSetupMesh = LookupGuestFn(table, tableBase, tableEnd, tableCount, kFnSetupMesh);
        g_fnAddMesh = LookupGuestFn(table, tableBase, tableEnd, tableCount, kFnAddMesh);
        g_fnGetMeshByIdx = LookupGuestFn(table, tableBase, tableEnd, tableCount, kFnGetMeshByIdx);
        g_fnGetMeshByName = LookupGuestFn(table, tableBase, tableEnd, tableCount, kFnGetMeshByName);
        g_fnHeapAlloc = LookupGuestFn(table, tableBase, tableEnd, tableCount, kFnHeapAlloc);
        g_fnHeapAllocDirect = LookupGuestFn(table, tableBase, tableEnd, tableCount, kFnHeapAllocDirect);
        g_fnHeapFree = LookupGuestFn(table, tableBase, tableEnd, tableCount, kFnHeapFree);
        g_fnDataMgrIsLoaded = LookupGuestFn(table, tableBase, tableEnd, tableCount, kFnDataMgrIsLoaded);
        g_fnDataMgrFindKind = LookupGuestFn(table, tableBase, tableEnd, tableCount, kFnDataMgrFindKind);
        g_fnDataMgrFindFreeSlot = LookupGuestFn(table, tableBase, tableEnd, tableCount, kFnDataMgrFindFreeSlot);
        g_fnDataSlotStartLoad = LookupGuestFn(table, tableBase, tableEnd, tableCount, kFnDataSlotStartLoad);
        g_fnDataSlotUpdateReady = LookupGuestFn(table, tableBase, tableEnd, tableCount, kFnDataSlotUpdateReady);
        g_fnDataSlotIncRef = LookupGuestFn(table, tableBase, tableEnd, tableCount, kFnDataSlotIncRef);
        g_fnDataSlotQueueSe = LookupGuestFn(table, tableBase, tableEnd, tableCount, kFnDataSlotQueueSe);
        g_fnEmManageEntryEm = LookupGuestFn(table, tableBase, tableEnd, tableCount, kFnEmManageEntryEm);
        g_fnEmManageReleaseEm = LookupGuestFn(table, tableBase, tableEnd, tableCount, kFnEmManageReleaseEm);
        g_fnSndSeCallGlobal = LookupGuestFn(table, tableBase, tableEnd, tableCount, kFnSndSeCallGlobal);
        g_fnSndBgmNodeRelease = LookupGuestFn(table, tableBase, tableEnd, tableCount, kFnSndBgmNodeRelease);
        g_fnAddGameLevelPt = LookupGuestFn(table, tableBase, tableEnd, tableCount, kFnAddGameLevelPt);
        g_fnIsMotEnd = LookupGuestFn(table, tableBase, tableEnd, tableCount, kFnIsMotEnd);
        g_fnEmPlayPairMot = LookupGuestFn(table, tableBase, tableEnd, tableCount, kFnEmPlayPairMot);
        g_fnSnapToGrabber = LookupGuestFn(table, tableBase, tableEnd, tableCount, kFnSnapToGrabber);
        g_fnRootRotApply = LookupGuestFn(table, tableBase, tableEnd, tableCount, kFnRootRotApply);
        g_fnRootPosApply = LookupGuestFn(table, tableBase, tableEnd, tableCount, kFnRootPosApply);
        g_fnIkSolve = LookupGuestFn(table, tableBase, tableEnd, tableCount, kFnIkSolve);
        g_fnCalcMatrix = LookupGuestFn(table, tableBase, tableEnd, tableCount, kFnCalcMatrix);
        g_fnCollisionSolidSetActive = LookupGuestFn(table, tableBase, tableEnd, tableCount, kFnCollisionSolidSetActive);
        g_fnEspSpawnPos = LookupGuestFn(table, tableBase, tableEnd, tableCount, kFnEspSpawnPos);
        g_fnEspFindEntry = LookupGuestFn(table, tableBase, tableEnd, tableCount, kFnEspFindEntry);
        g_fnOmbeSetup = LookupGuestFn(table, tableBase, tableEnd, tableCount, kFnOmbeSetup);

        int installed = 0;
        if (InstallOneHook(table, tableBase, tableEnd, tableCount, kFnArenaInit, &HookArenaInit, g_origArenaInit))
            ++installed;
        if (InstallOneHook(table, tableBase, tableEnd, tableCount, kFnHeapReset, &HookHeapReset, g_origHeapReset))
            ++installed;
        if (InstallOneHook(table, tableBase, tableEnd, tableCount, kFnSetupModel, &HookSetupModel, g_origSetupModel))
            ++installed;
        if (InstallOneHook(table, tableBase, tableEnd, tableCount, kFnModelDestroy, &HookModelDestroy, g_origModelDestroy))
            ++installed;
        if (InstallOneHook(table, tableBase, tableEnd, tableCount, kFnCalcParts, &HookCalcParts, g_origCalcParts))
            ++installed;
        if (InstallOneHook(table, tableBase, tableEnd, tableCount, kFnModelTrans, &HookModelTrans, g_origModelTrans))
            ++installed;
        if (InstallOneHook(table, tableBase, tableEnd, tableCount, kFnTagSetScr, &HookTagSetScr, g_origTagSetScr))
            ++installed;
        if (InstallOneHook(table, tableBase, tableEnd, tableCount, kFnTransScreen, &HookTransScreen, g_origTransScreen))
            ++installed;
        if (InstallOneHook(table, tableBase, tableEnd, tableCount, kFnSetTexExchange, &HookSetTextureExchange, g_origSetTexExchange))
            ++installed;
        if (InstallOneHook(table, tableBase, tableEnd, tableCount, kFnEventEndPlay, &HookEventEndPlay, g_origEventEndPlay))
            ++installed;
        if (InstallOneHook(table, tableBase, tableEnd, tableCount, kFnEventFreeData, &HookEventFreeData, g_origEventFreeData))
            ++installed;
        if (InstallOneHook(table, tableBase, tableEnd, tableCount, kFnComboStartNext, &HookComboStartNext, g_origComboStartNext))
            ++installed;
        if (InstallOneHook(table, tableBase, tableEnd, tableCount, kFnPlayMotion, &HookPlayMotion, g_origPlayMotion))
            ++installed;
        if (InstallOneHook(table, tableBase, tableEnd, tableCount, kFnGetComboMax, &HookGetComboMax, g_origGetComboMax))
            ++installed;
        if (InstallOneHook(table, tableBase, tableEnd, tableCount, kFnDashAttack, &HookDashAttack, g_origDashAttack))
            ++installed;
        if (InstallOneHook(table, tableBase, tableEnd, tableCount, kFnStompState, &HookStompState, g_origStompState))
            ++installed;
        if (InstallOneHook(table, tableBase, tableEnd, tableCount, kFnGetMessageAddr, &HookGetMessageAddr, g_origGetMessageAddr))
            ++installed;
        if (InstallOneHook(table, tableBase, tableEnd, tableCount, kFnEmManageMain, &HookEmManageMain, g_origEmManageMain))
            ++installed;
        if (InstallOneHook(table, tableBase, tableEnd, tableCount, kFnEm00Move, &HookEm00Move, g_origEm00Move))
            ++installed;
        if (InstallOneHook(table, tableBase, tableEnd, tableCount, kFnGetplayer, &HookGetplayer, g_origGetplayer))
            ++installed;
        if (InstallOneHook(table, tableBase, tableEnd, tableCount, kFnCreateDamageGive, &HookCreateDamageGive, g_origCreateDamageGive))
            ++installed;
        if (InstallOneHook(table, tableBase, tableEnd, tableCount, kFnCreateDamageTake, &HookCreateDamageTake, g_origCreateDamageTake))
            ++installed;
        if (InstallOneHook(table, tableBase, tableEnd, tableCount, kFnDamageSetTeam, &HookDamageSetTeam, g_origDamageSetTeam))
            ++installed;
        if (InstallOneHook(table, tableBase, tableEnd, tableCount, kFnDamageGiveCheck, &HookDamageGiveCheck, g_origDamageGiveCheck))
            ++installed;
        if (InstallOneHook(table, tableBase, tableEnd, tableCount, kFnCreateObj, &HookCreateObj, g_origCreateObj))
            ++installed;
        if (InstallOneHook(table, tableBase, tableEnd, tableCount, kFnIsTargetValid, &HookIsTargetValid, g_origIsTargetValid))
            ++installed;
        if (InstallOneHook(table, tableBase, tableEnd, tableCount, kFnGetTargetNear, &HookGetTargetNear, g_origGetTargetNear))
            ++installed;
        if (InstallOneHook(table, tableBase, tableEnd, tableCount, kFnGetTargetInCone, &HookGetTargetInCone, g_origGetTargetInCone))
            ++installed;
        if (InstallOneHook(table, tableBase, tableEnd, tableCount, kFnGetTargetInRadius, &HookGetTargetInRadius, g_origGetTargetInRadius))
            ++installed;
        if (InstallOneHook(table, tableBase, tableEnd, tableCount, kFnCountEmNearerPlayer, &HookCountEmNearerPlayer, g_origCountEmNearerPlayer))
            ++installed;
        if (InstallOneHook(table, tableBase, tableEnd, tableCount, kFnIsEnemyAlive, &HookIsEnemyAlive, g_origIsEnemyAlive))
            ++installed;
        if (InstallOneHook(table, tableBase, tableEnd, tableCount, kFnCountLiveByKind, &HookCountLiveByKind, g_origCountLiveByKind))
            ++installed;
        if (InstallOneHook(table, tableBase, tableEnd, tableCount, kFnDarkWorldUpdate, &HookDarkWorldUpdate, g_origDarkWorldUpdate))
            ++installed;
        if (InstallOneHook(table, tableBase, tableEnd, tableCount, kFnRegisterMiddleBossBar, &HookRegisterMiddleBossBar, g_origRegisterMiddleBossBar))
            ++installed;
        if (InstallOneHook(table, tableBase, tableEnd, tableCount, kFnCkEnemyActiveNear, &HookCkEnemyActiveNear, g_origCkEnemyActiveNear))
            ++installed;
        if (InstallOneHook(table, tableBase, tableEnd, tableCount, kFnScenarioMove, &HookScenarioMove, g_origScenarioMove))
            ++installed;
        if (InstallOneHook(table, tableBase, tableEnd, tableCount, kFnRoomMove, &HookRoomMove, g_origRoomMove))
            ++installed;
        if (InstallOneHook(table, tableBase, tableEnd, tableCount, kFnTaskWorkStep, &HookTaskWorkStep, g_origTaskWorkStep))
            ++installed;
        if (InstallOneHook(table, tableBase, tableEnd, tableCount, kFnTransFrame, &HookTransFrame, g_origTransFrame))
            ++installed;
        if (InstallOneHook(table, tableBase, tableEnd, tableCount, kFnColiseumCountLive, &HookColiseumCountLive, g_origColiseumCountLive))
            ++installed;
        if (InstallOneHook(table, tableBase, tableEnd, tableCount, kFnEmManageGetEm, &HookEmManageGetEm, g_origEmManageGetEm))
            ++installed;
        if (InstallOneHook(table, tableBase, tableEnd, tableCount, kFnEmManageCountKind, &HookEmManageCountKind, g_origEmManageCountKind))
            ++installed;
        if (InstallOneHook(table, tableBase, tableEnd, tableCount, kFnEmManageCkEmNear, &HookEmManageCkEmNear, g_origEmManageCkEmNear))
            ++installed;
        if (InstallOneHook(table, tableBase, tableEnd, tableCount, kFnEmManageReleaseAll, &HookEmManageReleaseAll, g_origEmManageReleaseAll))
            ++installed;
        if (InstallOneHook(table, tableBase, tableEnd, tableCount, kFnEmSetParamRoomInit, &HookEmSetParamRoomInit, g_origEmSetParamRoomInit))
            ++installed;
        if (InstallOneHook(table, tableBase, tableEnd, tableCount, kFnEmSetParamSaveDemon, &HookEmSetParamSaveDemon, g_origEmSetParamSaveDemon))
            ++installed;
        if (InstallOneHook(table, tableBase, tableEnd, tableCount, kFnSndBgmFadeOutAll, &HookSndBgmFadeOutAll, g_origSndBgmFadeOutAll))
            ++installed;
        if (InstallOneHook(table, tableBase, tableEnd, tableCount, kFnEm00HitReaction, &HookEm00HitReaction, g_origEm00HitReaction))
            ++installed;
        if (InstallOneHook(table, tableBase, tableEnd, tableCount, kFnSetPlCatched, &HookSetPlCatched, g_origSetPlCatched))
            ++installed;
        if (InstallOneHook(table, tableBase, tableEnd, tableCount, kFnCkPlCatched, &HookCkPlCatched, g_origCkPlCatched))
            ++installed;
        if (InstallOneHook(table, tableBase, tableEnd, tableCount, kFnCanStartGrab, &HookCanStartGrab, g_origCanStartGrab))
            ++installed;
        if (InstallOneHook(table, tableBase, tableEnd, tableCount, kFnCanGrabTarget, &HookCanGrabTarget, g_origCanGrabTarget))
            ++installed;
        if (InstallOneHook(table, tableBase, tableEnd, tableCount, kFnPlSetCatched, &HookPlSetCatched, g_origPlSetCatched))
            ++installed;
        if (InstallOneHook(table, tableBase, tableEnd, tableCount, kFnRegisterCirclePrompt, &HookRegisterCirclePrompt, g_origRegisterCirclePrompt))
            ++installed;
        if (InstallOneHook(table, tableBase, tableEnd, tableCount, kFnDataMgrLoadSeWait, &HookLoadSeWait, g_origLoadSeWait))
            ++installed;
        if (InstallOneHook(table, tableBase, tableEnd, tableCount, kFnDataMgrFindFreeSlot, &HookDataMgrFindFreeSlot, g_origDataMgrFindFreeSlot))
            ++installed;
        if (InstallOneHook(table, tableBase, tableEnd, tableCount, kFnHeapShrink, &HookHeapShrink, g_origHeapShrink))
            ++installed;
        if (InstallOneHook(table, tableBase, tableEnd, tableCount, kFnDvdReadAlloc, &HookDvdReadAlloc, g_origDvdReadAlloc))
            ++installed;
        if (InstallOneHook(table, tableBase, tableEnd, tableCount, kFnHeapFree, &HookHeapFreeGuard, g_origHeapFreeHook))
            ++installed;
        if (InstallOneHook(table, tableBase, tableEnd, tableCount, kFnHeapAllocDirect, &HookHeapAllocSpill, g_origHeapAllocSpill))
            ++installed;

        std::fprintf(stderr,
                     "[char-mod] DLC native engine hooks installed: %d/58 "
                     "(helpers: rm=%d alloc=%d setup=%d add=%d name=%d heap=%d free=%d esp=%d ombe=%d ik=%d | "
                     "summon: entry=%d rel=%d dload=%d se=%d bgmRel=%d)\n",
                     installed,
                     g_fnRemoveMesh ? 1 : 0,
                     g_fnAllocMeshSlot ? 1 : 0,
                     g_fnSetupMesh ? 1 : 0,
                     g_fnAddMesh ? 1 : 0,
                     g_fnGetMeshByName ? 1 : 0,
                     g_fnHeapAlloc ? 1 : 0,
                     g_fnHeapFree ? 1 : 0,
                     g_fnEspSpawnPos ? 1 : 0,
                     g_fnOmbeSetup ? 1 : 0,
                     g_fnIkSolve ? 1 : 0,
                     g_fnEmManageEntryEm ? 1 : 0,
                     g_fnEmManageReleaseEm ? 1 : 0,
                     g_fnDataSlotStartLoad ? 1 : 0,
                     g_fnSndSeCallGlobal ? 1 : 0,
                     g_fnSndBgmNodeRelease ? 1 : 0);
        std::fflush(stderr);
        return installed;
    }
} // namespace pcsx2gs
