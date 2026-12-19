#pragma once

#include <cstddef>
#include <cstdint>

namespace pcsx2gs
{
    struct EmbeddedGodlyHandManMot
    {
        const char *name;
        uint16_t pl00Slot;
        uint16_t frames;
        uint8_t flags;
        const uint8_t *data;
        uint32_t size;
    };

    const uint8_t *GetGodlyHandManTm3Data(size_t &outSize);
    const uint8_t *GetGodlyHandManScrData(size_t &outSize);
    const EmbeddedGodlyHandManMot *GetGodlyHandManMotTable(size_t &outCount);
    const EmbeddedGodlyHandManMot *FindGodlyHandManMotByName(const char *name);
} // namespace pcsx2gs
