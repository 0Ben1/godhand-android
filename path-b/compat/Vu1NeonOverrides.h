#pragma once

#include <cstdint>

namespace pcsx2gs
{
    void InitVu1NeonOverrides();
    void EnsureVu1NeonOverridesRegistered();
    void LogVu1NeonStats(uint64_t fields);
    const char *GetVu1NeonStatus();
}
