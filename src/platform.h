#pragma once
#include <cstdint>
#include <cstring>
#include <string>

#ifdef _WIN32
#include <windows.h>
#define EXPORT extern "C" __declspec(dllexport)
#else
#include <dlfcn.h>
#include <link.h>
#include <sys/mman.h>
#include <unistd.h>
#include <cstdio>
#define EXPORT extern "C" __attribute__((visibility("default")))
#endif

#if defined(_WIN32) && !defined(_WIN64)
#define MEMBERCALL __thiscall
#define HOOKCALL __fastcall
#define HOOK_SELF void *self, void *
#else
#define MEMBERCALL
#define HOOKCALL
#define HOOK_SELF void *self
#endif

namespace platform {

struct Module {
    void *handle = nullptr;
    std::string path;
};

#ifdef _WIN32
inline Module find(const char *name) {
    Module found;
    found.handle = GetModuleHandleA((std::string(name) + ".dll").c_str());
    return found;
}

inline void *symbol(const Module &library, const char *name) {
    return (void *)GetProcAddress((HMODULE)library.handle, name);
}

inline bool contains(const Module &library, const void *address) {
    MEMORY_BASIC_INFORMATION info;
    return VirtualQuery(address, &info, sizeof(info)) && info.AllocationBase == library.handle;
}

inline bool writeSlot(void **slot, void *value) {
    DWORD protection;
    if (!VirtualProtect(slot, sizeof(void *), PAGE_EXECUTE_READWRITE, &protection)) return false;
    *slot = value;
    VirtualProtect(slot, sizeof(void *), protection, &protection);
    return true;
}
#else
struct Search {
    std::string names[2];
    std::string path;
};

inline int match(dl_phdr_info *info, size_t, void *data) {
    Search *search = static_cast<Search *>(data);
    const char *base = std::strrchr(info->dlpi_name, '/');
    base = base ? base + 1 : info->dlpi_name;
    if (search->names[0] != base && search->names[1] != base) return 0;
    search->path = info->dlpi_name;
    return 1;
}

inline Module find(const char *name) {
    Module found;
    Search search = {{std::string(name) + ".so", std::string(name) + "_srv.so"}, ""};
    if (!dl_iterate_phdr(match, &search)) return found;
    found.handle = dlopen(search.path.c_str(), RTLD_LAZY | RTLD_NOLOAD);
    found.path = search.path;
    return found;
}

inline void *symbol(const Module &library, const char *name) {
    return dlsym(library.handle, name);
}

inline bool contains(const Module &library, const void *address) {
    Dl_info info;
    return dladdr(address, &info) && info.dli_fname && library.path == info.dli_fname;
}

inline int protectionOf(uintptr_t address) {
    int protection = PROT_READ;
    FILE *maps = std::fopen("/proc/self/maps", "r");
    if (!maps) return protection;

    char line[512];
    while (std::fgets(line, sizeof(line), maps)) {
        unsigned long long start, end;
        char flags[5];
        if (std::sscanf(line, "%llx-%llx %4s", &start, &end, flags) != 3) continue;
        if (address < start || address >= end) continue;
        protection = (flags[0] == 'r' ? PROT_READ : 0) | (flags[1] == 'w' ? PROT_WRITE : 0) | (flags[2] == 'x' ? PROT_EXEC : 0);
        break;
    }

    std::fclose(maps);
    return protection;
}

inline bool writeSlot(void **slot, void *value) {
    uintptr_t size = sysconf(_SC_PAGESIZE);
    void *page = (void *)((uintptr_t)slot & ~(size - 1));
    int protection = protectionOf((uintptr_t)slot);
    if (mprotect(page, size, protection | PROT_WRITE) != 0) return false;
    *slot = value;
    mprotect(page, size, protection);
    return true;
}
#endif

}
