#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace pcsx2gs
{
    enum class CharacterModel : int
    {
        Gene = 0,
        StickmanInk = 1,
        StickmanWhite = 2,
        StickmanNeon = 3,
        GreenDemon = 4,
        PurpleDemon = 5,
        RedDemon = 6,
        Azel = 7,
        TownCitizen = 8,
        GodlyHandMan = 9,
        Summoner = 10,
        Count = 11,
    };

    // Moveset slot IDs (comboId):
    //   0 = Square 6-hit chain (comboStep 0..5)
    //   1 = Neutral Triangle
    //   2 = Neutral Cross
    //   3 = Down + Square
    //   4 = Down + Triangle
    //   5 = Down + Cross
    //   6 = Forward (Up) + Triangle (walking/standing stick forward)
    //   7 = Forward (Up) + Cross    (walking/standing stick forward)
    //   8 = Dash + Square           (state 0x0c, sub 0 — running/full-push forward)
    //   9 = Dash + Triangle         (state 0x0c, sub 1 — running/full-push forward)
    //  10 = Dash + Cross            (state 0x0c, sub 2 — running/full-push forward)
    constexpr int kMaxMoveSlotIds = 11;

    struct NativeMoveEntry
    {
        uint8_t comboId = 0;         // 0..10 (see kMaxMoveSlotIds above)
        uint8_t comboStep = 0;       // 0..5 for Square chain (comboId 0), 0 for slots 1..10
        uint16_t baseSkillId = 0;    // PL_SKILL (0..113) providing damage/reaction/guardbreak/launch or gap-fill move
        bool usesNativeMot = false;  // true = override MOT+SEQ with character's own ISO/custom animation
        std::string label;
        std::vector<uint8_t> motData;          // raw PS2 "mtb3" bytes
        std::vector<uint8_t> seqData;          // synthesized player-compatible "SEQ\0" bytes (raw / default)
        std::vector<uint8_t> seqDataNormal;    // optional Normal speed-tier SEQ (pl+0x5f2 < 3, used by GodlyHandMan)
        std::vector<uint8_t> seqDataUnleashed; // optional Unleashed speed-tier SEQ (pl+0x5f2 == 3, used by GodlyHandMan)
    };

    // Per-pl00.dat-slot MOT override (locomotion, dodges, hit reactions, taunt, roulette, R2)
    // Preserves 100% of Capcom's original SEQ\0 logic -> zero softlocks!
    struct SlotMotOverride
    {
        uint16_t pl00Slot = 0;
        uint8_t flags = 0; // 0=one-shot, 1=loop
        std::string label;
        std::vector<uint8_t> motData;
    };

    // Contextual Circle (O) gag animation (stunned enemy grab/spank/pummel, downed stomp, or open O kick)
    struct CircleGagEntry
    {
        // kind:
        //   0 = stunned enemy O grab/pummel/spank (rotates across all kind==0 entries!)
        //   1 = downed enemy O stomp intro/mash loop (state 0x11 sub 0/2)
        //   2 = downed enemy O stomp finisher (state 0x11 sub 4)
        //   3 = open neutral O kick (state 0x10 sub 0)
        //   4 = open Down+O kick (state 0x10 sub 1)
        uint8_t kind = 0;
        std::string label;
        std::vector<uint8_t> motData; // authored Type-0/Type-5 "mtb3" bytes (rescaled at runtime to exact origFrames!)
    };

    struct NativeCharacterAssets
    {
        bool valid = false;
        CharacterModel model = CharacterModel::Gene;
        std::string name;
        float authenticScale = 1.0f;  // Capcom official cObj::m_scale (1.20f Demons, 1.05f Azel, 1.00f Gene/Stickman/Citizen)
        float minVertexY = 0.0f;
        float maxVertexY = 1.85f;
        int scrNodeCount = 0;
        int boneCount = 32;
        bool hidePlayerCoat = false;  // Hide pl01/pl03/pl06/pl08/pl0a/pl12 coat-tails
        std::vector<uint8_t> tm3Data; // Native PS2 "TM3\0" container
        std::vector<uint8_t> mdData;  // Native PS2 "scr\0" + "mdb\0" container (32-bone normalized, *_mip stripped)
        std::vector<NativeMoveEntry> moveset; // Complete 16-move set (Square 1..6 + neutral/directional/dash slots 1..10)
        std::vector<CircleGagEntry> circleGags; // Hilarious O contextual animations (Town Citizen)
        std::vector<SlotMotOverride> slotMotOverrides; // Full pl00 slot MOT overrides (GodlyHandMan locomotion/dodges/roulette/R2)
    };

    // Self-contained DLC character metadata descriptor (used by UI, staging, and runtime hooks
    // so every character is treated as a first-class standalone DLC entry decoupled from Gene).
    struct DlcCharacterDescriptor
    {
        CharacterModel model = CharacterModel::Gene;
        const char *code = "gene";
        const char *displayName = "Gene (Original)";
        float authenticScale = 1.0f;
        bool isDlcCharacter = false;
        bool hideGeneCoat = false;
        bool hasDynamicCape = false;
        bool hasCustomMoveset = false;
        bool hasCustomRouletteUi = false;
    };

    const DlcCharacterDescriptor &GetDlcCharacterDescriptor(CharacterModel model);

    void IsoModelSetIsoPath(const char *path);
    void IsoModelPreloadAsync(CharacterModel model);

    // Returns cached native PS2 TM3 + SCR/MDB + moveset for `model`, or nullptr if unavailable/loading.
    // Never blocks on GameThread unless `allowSyncLoad` is true; triggers async preload if not yet ready.
    const NativeCharacterAssets *IsoModelGetAssets(CharacterModel model, bool allowSyncLoad = false);

    // Extracts and caches Gene's pristine 9,280-byte 128x64 8bpp Roulette TIM2 plaque [0..30]
    // directly from etc/core_usa.bin inside the ISO (heals legacy GodlyHandMan save states cleanly!).
    bool IsoModelGetOrigRouletteTm2(uint32_t coreUsaSubIdx, uint8_t *outBuf, size_t bufSize);

    // Returns cached raw em/em20.dat archive (~1.24 MB, containing Green/Purple/Red Demons)
    // directly from the ISO for instant zero-DVD-yield Allied Demon summoning, or nullptr if loading.
    const std::vector<uint8_t> *IsoModelGetEm20Dat(bool triggerAsyncPreload = true);

    // Reads any exact unpadded file (e.g. "em/em56.dat") directly from _DATA.AFS inside the ISO.
    // Used by HookDvdReadAlloc's OOM-rescue path when Heap 2 can fit exact fileSize without
    // CRI ADXF's 2048-byte sector rounding overrun.
    bool IsoModelReadAfsFile(const char *afsPath, std::vector<uint8_t> &outBlob);

    // Human-readable name & Capcom scale for logging/UI.
    const char *CharacterModelName(CharacterModel model);
    float CharacterModelAuthenticScale(CharacterModel model);
} // namespace pcsx2gs
