#pragma once

// ViiSports (Wii Sports Resort PAL RZTP01): single-region identity mapping.
// MKW_GADDR(addr) / MKW_GADDR_CT(addr) pass through the verified PAL RZTP01
// guest address directly without MKW multi-region delta tables.

#include <cstddef>
#include <cstdint>

namespace GuestRegion {

enum class Id : uint8_t {
    Pal = 0,
    NtscU = 1,
    NtscJ = 2,
};
inline constexpr size_t kCount = 3;

struct Row {
    uint32_t address[kCount];

    constexpr uint32_t In(Id region) const { return address[static_cast<size_t>(region)]; }
};

struct Mapping {
    bool found;
    uint32_t address;
};

constexpr Mapping Map(uint32_t pal, Id /*region*/) {
    return {true, pal};
}

constexpr Row RowOf(uint32_t pal) {
    return Row{{pal, pal, pal}};
}

} // namespace GuestRegion

// Defined by runtime/game for the translated region.
extern "C" const uint8_t kMkwGuestRegion;

namespace GuestRegion {

inline Id Current() noexcept { return static_cast<Id>(kMkwGuestRegion); }

template <uint32_t Pal>
inline uint32_t Address() noexcept {
    return Pal;
}

template <uint32_t Pal>
inline bool Is(uint32_t target) noexcept {
    return target == Pal;
}

[[noreturn]] void FatalUnknownAddress(uint32_t pal) noexcept;

inline uint32_t Translate(uint32_t pal) noexcept {
    return pal;
}

struct Facts {
    const char* gameId;
    char letter;
    uint32_t gameCode;
    uint32_t viTvFormat;
    uint32_t mem1ArenaLo;
    // setting.txt defaults for a new NAND
    const char* area;
    const char* model;
    const char* productCode;
    const char* video;
    const char* gameRegion;
};

inline constexpr Facts kFacts[kCount] = {
    {"RZTP01", 'P', 0x525A5450u, 1u, 0x807E9080u, "EUR", "RVL-001(EUR)", "LEH", "PAL", "EU"},
    {"RZTP01", 'P', 0x525A5450u, 1u, 0x807E9080u, "EUR", "RVL-001(EUR)", "LEH", "PAL", "EU"},
    {"RZTP01", 'P', 0x525A5450u, 1u, 0x807E9080u, "EUR", "RVL-001(EUR)", "LEH", "PAL", "EU"},
};

inline const Facts& CurrentFacts() noexcept { return kFacts[0]; }

} // namespace GuestRegion

#define MKW_GADDR(pal) (::GuestRegion::Address<0x##pal##u>())

#if defined(MKW_TRANSLATED_GUEST_REGION)
#define MKW_GADDR_CT(pal) (0x##pal##u)
#endif
