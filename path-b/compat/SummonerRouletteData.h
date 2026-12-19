#pragma once

#include <cstddef>
#include <cstdint>

namespace pcsx2gs
{
    constexpr uint32_t kSummonerRouletteCount = 31u;
    constexpr uint32_t kSummonerRouletteTm2Size = 9280u;
    constexpr uint8_t kSummonerRouletteTm2SigByte = 0x56u; // 'V' in reserved TIM2 header byte +0x0f

    const uint8_t *GetSummonerRouletteTm2(uint32_t coreUsaSubIdx);
    const uint16_t *GetSummonerRouletteMsg(uint32_t reelId, size_t &outUnitCount);
} // namespace pcsx2gs
