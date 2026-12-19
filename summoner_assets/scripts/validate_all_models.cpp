#include "GodHandIsoModel.h"
#include "GodlyHandManRouletteData.h"
#include "SummonerRouletteData.h"
#include "SummonerAssetsData.h"

#include <cstdio>
#include <cstring>
#include <unordered_set>

using namespace pcsx2gs;

static uint64_t FnvHash(const std::vector<uint8_t> &v)
{
    uint64_t h = 14695981039346656037ull;
    for (uint8_t b : v)
    {
        h ^= b;
        h *= 1099511628211ull;
    }
    return h ^ (static_cast<uint64_t>(v.size()) << 32u);
}

static uint32_t Align64(uint32_t v) { return (v + 63u) & ~63u; }

int main(int argc, char **argv)
{
    const char *isoPath = (argc > 1) ? argv[1] : "godhand.iso";
    IsoModelSetIsoPath(isoPath);

    int fails = 0;
    auto check = [&](bool cond, const char *msg) {
        if (!cond)
        {
            std::printf("  [FAIL] %s\n", msg);
            ++fails;
        }
    };

    std::printf("=== Validating ALL %d Character Models (0..%d) ===\n",
                static_cast<int>(CharacterModel::Count),
                static_cast<int>(CharacterModel::Count) - 1);

    for (int id = 0; id < static_cast<int>(CharacterModel::Count); ++id)
    {
        const auto cm = static_cast<CharacterModel>(id);
        const auto &desc = GetDlcCharacterDescriptor(cm);
        const NativeCharacterAssets *a = IsoModelGetAssets(cm, true);
        if (id == 0 && !a)
        {
            std::printf("  [SKIP] id=0 Gene (ISO not present at %s)\n", isoPath);
            continue;
        }
        if (id >= 1 && id <= 8 && !a)
        {
            std::printf("  [SKIP] id=%d %s (ISO not present at %s)\n", id, desc.displayName, isoPath);
            continue;
        }
        check(a != nullptr && a->valid, desc.displayName);
        if (!a || !a->valid)
            continue;

        // Compute exact projected 1.0 MB DLC Partition size matching StageDlcPackage()
        std::unordered_set<uint64_t> seenMots;
        uint32_t moveBytes = 0;
        auto accMot = [&](const std::vector<uint8_t> &m) {
            if (m.empty()) return;
            uint64_t h = FnvHash(m);
            if (seenMots.insert(h).second)
                moveBytes += Align64(static_cast<uint32_t>(m.size()));
        };
        int nativeMoves = 0;
        for (const auto &m : a->moveset)
        {
            if (m.usesNativeMot)
            {
                ++nativeMoves;
                check(m.motData.size() >= 32 && std::memcmp(m.motData.data(), "mtb3", 4) == 0, m.label.c_str());
                check(m.seqData.size() >= 32 && std::memcmp(m.seqData.data(), "SEQ\0", 4) == 0, m.label.c_str());
                accMot(m.motData);
                moveBytes += Align64(static_cast<uint32_t>(m.seqData.size()));
                if (!m.seqDataNormal.empty()) moveBytes += Align64(static_cast<uint32_t>(m.seqDataNormal.size()));
                if (!m.seqDataUnleashed.empty()) moveBytes += Align64(static_cast<uint32_t>(m.seqDataUnleashed.size()));
            }
        }
        for (const auto &ov : a->slotMotOverrides)
        {
            check(ov.motData.size() >= 32 && std::memcmp(ov.motData.data(), "mtb3", 4) == 0, ov.label.c_str());
            accMot(ov.motData);
        }
        if (!a->circleGags.empty())
        {
            moveBytes += 12288u * 2u;
            for (const auto &g : a->circleGags)
            {
                check(g.motData.size() >= 32 && std::memcmp(g.motData.data(), "mtb3", 4) == 0, g.label.c_str());
                moveBytes += Align64(static_cast<uint32_t>(g.motData.size()));
            }
        }

        const uint32_t tm3Sz = Align64(static_cast<uint32_t>(a->tm3Data.size()));
        const uint32_t mdSz = Align64(static_cast<uint32_t>(a->mdData.size()));
        const uint32_t rouletteSz = (cm == CharacterModel::GodlyHandMan || cm == CharacterModel::Summoner) ? 4096u : 0u;
        const uint32_t scratchSz = (cm == CharacterModel::Summoner) ? 0x2000u : 0u;
        const uint32_t totalPart = Align64(64u + tm3Sz + mdSz + moveBytes + rouletteSz + scratchSz + 256u);

        std::printf("  [OK] id=%2d %-28s | tm3=%6zuB md=%6zuB | moves=%2zu(nat=%2d) slots=%2zu grabs=%zu | dlcPart=%7u / 1048576 B (%.1f%%)\n",
                    id, desc.displayName, a->tm3Data.size(), a->mdData.size(),
                    a->moveset.size(), nativeMoves, a->slotMotOverrides.size(), a->circleGags.size(),
                    totalPart, totalPart * 100.0 / 1048576.0);

        check(a->mdData.size() >= 32 && std::memcmp(a->mdData.data(), "scr\0", 4) == 0, "valid scr header");
        check(a->tm3Data.size() + a->mdData.size() <= 470656u || id == 0, "TM3+SCR <= 470,656 B");
        if (id > 0)
            check(totalPart <= 1048576u, "DLC Partition <= 1,048,576 B");

        if (cm == CharacterModel::Summoner)
        {
            check(nativeMoves == 16, "Vex has 16 unique native moves");
            check(a->circleGags.size() == 3, "Vex has 3 contextual circle grabs");
            bool foundChant = false;
            int rlCount = 0;
            for (const auto &ov : a->slotMotOverrides)
            {
                if (ov.pl00Slot == 0xff01u) foundChant = true;
                if (ov.flags == 2u) ++rlCount;
            }
            check(foundChant, "Vex summon_chant staged at 0xFF01");
            check(rlCount == 25, "Vex has all 25 Roulette MOTs");
            check(desc.hasDynamicCape && desc.hasCustomMoveset && desc.hasCustomRouletteUi, "Vex descriptor flags");
        }
    }

    // Validate GodlyHandMan & Vex Roulette TIM2 plaques and Bank 3 glyph messages
    std::printf("=== Validating Custom Roulette UI (GodlyHandMan 'S' & Vex 'V') ===\n");
    for (uint32_t i = 0; i < 31u; ++i)
    {
        const uint8_t *sTm2 = GetGodlyHandManRouletteTm2(i);
        check(sTm2 != nullptr && std::memcmp(sTm2, "TIM2", 4) == 0 && sTm2[0x0f] == 0x53u, "GodlyHandMan TIM2");
        size_t sLen = 0;
        const uint16_t *sMsg = GetGodlyHandManRouletteMsg(i, sLen);
        check(sMsg != nullptr && sLen > 1 && sMsg[sLen - 1] == 0x8001u, "GodlyHandMan Bank3 msg");

        const uint8_t *vTm2 = GetSummonerRouletteTm2(i);
        check(vTm2 != nullptr && std::memcmp(vTm2, "TIM2", 4) == 0 && vTm2[0x0f] == 0x56u, "Vex TIM2");
        size_t vLen = 0;
        const uint16_t *vMsg = GetSummonerRouletteMsg(i, vLen);
        check(vMsg != nullptr && vLen > 1 && vMsg[vLen - 1] == 0x8001u, "Vex Bank3 msg");
    }

    std::printf("=== TOTAL FAILS: %d ===\n", fails);
    return fails == 0 ? 0 : 1;
}
