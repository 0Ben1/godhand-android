#pragma once

#include <cstddef>
#include <cstdint>

namespace pcsx2gs
{
    constexpr uint32_t kGodlyHandManRouletteCount = 31u;
    constexpr uint32_t kGodlyHandManRouletteTm2Size = 9280u;
    constexpr uint8_t kGodlyHandManRouletteTm2SigByte = 0x53u; // TIM2 pad byte +0x0f marker ('S')

    // Returns pointer to the 9,280-byte 128x64 8bpp TIM2 for core_usa.bin[subIdx] (0..30).
    const uint8_t *GetGodlyHandManRouletteTm2(uint32_t coreUsaSubIdx);

    // Returns pointer to God Hand Bank 3 native 16-bit glyph stream (0x8001-terminated)
    // for msgId = 0x30d1 + reelId (reelId 0..30). Writes glyph count (including 0x8001) to outLen.
    const uint16_t *GetGodlyHandManRouletteMsg(uint32_t reelId, size_t &outLen);
} // namespace pcsx2gs
