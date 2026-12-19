#pragma once

#include <cstddef>
#include <cstdint>

namespace pcsx2gs
{
    struct EmbeddedSummonerMot
    {
        const char *name;
        uint16_t pl00Slot;
        uint16_t frames;
        uint8_t flags;
        const uint8_t *data;
        uint32_t size;
    };

    const uint8_t *GetSummonerTm3Data(size_t &outSize);
    const uint8_t *GetSummonerScrData(size_t &outSize);
    const EmbeddedSummonerMot *GetSummonerMotTable(size_t &outCount);
    const EmbeddedSummonerMot *FindSummonerMotByName(const char *name);
} // namespace pcsx2gs
