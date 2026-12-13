#include "session_host.hpp"
#include "libretro.h"
#include <algorithm>
#include <charconv>
#include <cstdint>

namespace {
constexpr std::uint32_t kernelBase = 0x08000000;
constexpr std::uint32_t userBase = 0x08800000;
constexpr std::size_t pageSize = 0x100000;
}

// The Windows libretro runtime exposes the PSP memory map through SYSTEM_RAM.
extern "C" bool tico_work_ram(unsigned region, const std::uint8_t** data, std::size_t* size,
                              std::uint32_t* address, std::uint32_t* bank) {
    if (region != 0) return false;
    const auto ram = static_cast<const std::uint8_t*>(retro_get_memory_data(RETRO_MEMORY_SYSTEM_RAM));
    const auto capacity = retro_get_memory_size(RETRO_MEMORY_SYSTEM_RAM);
    const auto choice = woplay_host::option("ppsspp_search_page","0");
    unsigned page = 0;
    const auto parsed = std::from_chars(choice.data(),choice.data()+choice.size(),page);
    if (parsed.ec != std::errc{} || parsed.ptr != choice.data()+choice.size()) page = 0;
    const std::size_t offset = userBase-kernelBase+std::min(page,55U)*pageSize;
    if (!ram || offset >= capacity) return false;
    *data = ram+offset;
    *size = std::min(pageSize,capacity-offset);
    *address = kernelBase+static_cast<std::uint32_t>(offset);
    *bank = 0;
    return true;
}

extern "C" bool tico_write_work_ram(std::uint32_t address, std::uint32_t bank, unsigned width,
                                    std::uint32_t value) {
    if (address < userBase || bank != 0 || (width != 1 && width != 2 && width != 4)) return false;
    const auto ram = static_cast<std::uint8_t*>(retro_get_memory_data(RETRO_MEMORY_SYSTEM_RAM));
    const auto capacity = retro_get_memory_size(RETRO_MEMORY_SYSTEM_RAM);
    const std::size_t offset = address-kernelBase;
    if (!ram || offset >= capacity || width > capacity-offset) return false;
    for (unsigned i = 0; i < width; ++i)
        ram[offset+i] = static_cast<std::uint8_t>(value >> (8*i));
    return true;
}
