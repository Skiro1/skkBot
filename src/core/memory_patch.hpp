#pragma once

#include <Geode/platform/platform.hpp>

#ifdef GEODE_IS_WINDOWS
#include <Windows.h>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <vector>

namespace skk::mem {

inline bool patchBytes(uintptr_t address, const void* bytes, size_t size) {
    if (!address || !bytes || size == 0) return false;

    auto* dst = reinterpret_cast<void*>(address);
    DWORD oldProtect = 0;
    if (!VirtualProtect(dst, size, PAGE_EXECUTE_READWRITE, &oldProtect)) {
        return false;
    }

    std::memcpy(dst, bytes, size);

    DWORD tmp = 0;
    VirtualProtect(dst, size, oldProtect, &tmp);
    FlushInstructionCache(GetCurrentProcess(), dst, size);
    return true;
}

inline bool patchBytes(uintptr_t address, const std::vector<uint8_t>& bytes) {
    return patchBytes(address, bytes.data(), bytes.size());
}

}

#endif
