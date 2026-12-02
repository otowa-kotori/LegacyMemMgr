#pragma once

#include <windows.h>
#include <stdint.h>
#include <stddef.h>

// ============================================================================
// Fixed-Capacity Anti-Freeze Constants (Zero-Malloc Hot Path)
// ============================================================================
constexpr uint32_t MAX_PROCS              = 4096;
constexpr size_t   MIN_RAW_SNAP_BUF_SIZE  = 2048 * 1024; // 2.0 MB minimum kernel snapshot buffer
constexpr uint32_t HISTORY_LEN            = 600;         // 600 points for Phys% & Commit%

// Protection Levels
constexpr uint8_t PROT_NORMAL         = 0; // Normal user/background process
constexpr uint8_t PROT_WARN_SHELL     = 1; // Shell/Desktop/Host: manual confirm, never auto-recommend
constexpr uint8_t PROT_CRITICAL_SYS   = 2; // Core OS / Self: strictly blocked from termination

// Sort Columns for Process Virtual ListView
enum ProcSortColumn : int {
    COL_NAME       = 0,
    COL_PID        = 1,
    COL_PRIVATE_WS = 2,
    COL_WORKING_SET= 3,
    COL_COMMIT     = 4,
    COL_TREE_COMMIT= 5,
    COL_CPU        = 6,
    COL_THREADS    = 7,
    COL_COUNT      = 8
};

// ============================================================================
// Complete x64 NT Kernel Structures & Prototypes
// ============================================================================
using NTSTATUS = LONG;
constexpr NTSTATUS STATUS_INFO_LENGTH_MISMATCH_NT = static_cast<NTSTATUS>(0xC0000004L);
constexpr ULONG SystemProcessInformationClass     = 5;
constexpr ULONG SystemMemoryListInformationClass  = 80;

enum SYSTEM_MEMORY_LIST_COMMAND : int {
    MemoryCaptureAccessedBits          = 0,
    MemoryCaptureAndResetAccessedBits  = 1,
    MemoryEmptyWorkingSets             = 2,
    MemoryFlushModifiedList            = 3,
    MemoryPurgeStandbyList             = 4,
    MemoryPurgeLowPriorityStandbyList  = 5
};

struct UNICODE_STRING_NT {
    USHORT Length;
    USHORT MaximumLength;
    ULONG  ReservedPad;
    PWSTR  Buffer;
};

struct SYSTEM_PROCESS_INFORMATION_FULL {
    ULONG             NextEntryOffset;               // +0x00
    ULONG             NumberOfThreads;               // +0x04
    LARGE_INTEGER     WorkingSetPrivateSize;         // +0x08
    ULONG             HardFaultCount;                // +0x10
    ULONG             NumberOfThreadsHighWatermark;  // +0x14
    ULONGLONG         CycleTime;                     // +0x18
    LARGE_INTEGER     CreateTime;                    // +0x20
    LARGE_INTEGER     UserTime;                      // +0x28
    LARGE_INTEGER     KernelTime;                    // +0x30
    UNICODE_STRING_NT ImageName;                     // +0x38
    LONG              BasePriority;                  // +0x48
    HANDLE            UniqueProcessId;               // +0x50
    HANDLE            InheritedFromUniqueProcessId;  // +0x58
    ULONG             HandleCount;                   // +0x60
    ULONG             SessionId;                     // +0x64
    ULONG_PTR         UniqueProcessKey;              // +0x68
    SIZE_T            PeakVirtualSize;               // +0x70
    SIZE_T            VirtualSize;                   // +0x78
    ULONG             PageFaultCount;                // +0x80
    SIZE_T            PeakWorkingSetSize;            // +0x88
    SIZE_T            WorkingSetSize;                // +0x90
    SIZE_T            QuotaPeakPagedPoolUsage;       // +0x98
    SIZE_T            QuotaPagedPoolUsage;           // +0xA0
    SIZE_T            QuotaPeakNonPagedPoolUsage;    // +0xA8
    SIZE_T            QuotaNonPagedPoolUsage;        // +0xB0
    SIZE_T            PagefileUsage;                 // +0xB8
    SIZE_T            PeakPagefileUsage;             // +0xC0
    SIZE_T            PrivatePageCount;              // +0xC8
    LARGE_INTEGER     ReadOperationCount;            // +0xD0
    LARGE_INTEGER     WriteOperationCount;           // +0xD8
    LARGE_INTEGER     OtherOperationCount;           // +0xE0
    LARGE_INTEGER     ReadTransferCount;             // +0xE8
    LARGE_INTEGER     WriteTransferCount;            // +0xF0
    LARGE_INTEGER     OtherTransferCount;            // +0xF8
};

static_assert(sizeof( void* ) == 8, "LegacyMemMgr targets x64 Windows.");
static_assert(offsetof(SYSTEM_PROCESS_INFORMATION_FULL, WorkingSetPrivateSize) == 0x08, "SPI WorkingSetPrivateSize offset mismatch");
static_assert(offsetof(SYSTEM_PROCESS_INFORMATION_FULL, CreateTime) == 0x20, "SPI CreateTime offset mismatch");
static_assert(offsetof(SYSTEM_PROCESS_INFORMATION_FULL, ImageName) == 0x38, "SPI ImageName offset mismatch");
static_assert(offsetof(SYSTEM_PROCESS_INFORMATION_FULL, UniqueProcessId) == 0x50, "SPI UniqueProcessId offset mismatch");
static_assert(offsetof(SYSTEM_PROCESS_INFORMATION_FULL, InheritedFromUniqueProcessId) == 0x58, "SPI ParentPID offset mismatch");
static_assert(offsetof(SYSTEM_PROCESS_INFORMATION_FULL, WorkingSetSize) == 0x90, "SPI WorkingSetSize offset mismatch");
static_assert(offsetof(SYSTEM_PROCESS_INFORMATION_FULL, PagefileUsage) == 0xB8, "SPI PagefileUsage offset mismatch");
static_assert(offsetof(SYSTEM_PROCESS_INFORMATION_FULL, PrivatePageCount) == 0xC8, "SPI PrivatePageCount offset mismatch");
static_assert(sizeof(SYSTEM_PROCESS_INFORMATION_FULL) == 0x100, "SPI total size mismatch");

using PFN_NtQuerySystemInformation = NTSTATUS (NTAPI*)(
    ULONG SystemInformationClass,
    PVOID SystemInformation,
    ULONG SystemInformationLength,
    PULONG ReturnLength
);

using PFN_NtSetSystemInformation = NTSTATUS (NTAPI*)(
    ULONG SystemInformationClass,
    PVOID SystemInformation,
    ULONG SystemInformationLength
);

using PFN_NtSuspendProcess = NTSTATUS (NTAPI*)(
    HANDLE ProcessHandle
);

// ============================================================================
// Core Fixed-Size Data Records
// ============================================================================
struct ProcRecord {
    uint32_t pid;
    uint32_t parentPid;
    uint32_t sessionId;
    uint32_t threads;
    uint32_t handles;
    uint32_t treeProcCount;
    int64_t  createTime;
    uint64_t cpuTotalTicks;    // KernelTime + UserTime (100ns units)
    uint64_t workingSetBytes;
    uint64_t privateWsBytes;
    uint64_t commitBytes;
    uint64_t treeCommitBytes;
    uint16_t cpuPermille;      // 125 == 12.5%
    uint8_t  protectionLevel;  // PROT_NORMAL / PROT_WARN_SHELL / PROT_CRITICAL_SYS
    uint8_t  reserved;
    wchar_t  name[64];
};

struct SysMemStats {
    uint64_t totalPhysBytes;
    uint64_t availPhysBytes;
    uint64_t usedPhysBytes;
    uint64_t systemCacheBytes;
    uint64_t commitTotalBytes;
    uint64_t commitLimitBytes;
    uint64_t commitPeakBytes;
    uint64_t kernelPagedBytes;
    uint64_t kernelNonPagedBytes;
    uint32_t totalHandles;
    uint32_t totalThreads;
    uint32_t totalProcesses;
    uint32_t physUsedPct;        // 0..100
    uint32_t commitUsedPct;      // 0..100
    uint16_t physUsedPermille;   // 0..1000
    uint16_t commitUsedPermille; // 0..1000
    uint64_t selfPrivateBytes;
    uint64_t selfWorkingSetBytes;
};

struct AppConfig {
    bool     enableAlertBanner;
    bool     enableAlertSound;
    bool     autoTrimOnAlert;
    uint32_t physAlertPct;       // 50..99 (default 85)
    uint32_t commitAlertPct;     // 50..99 (default 88)
    uint32_t alertCooldownSec;   // default 30
    bool     alwaysOnTop;
    bool     closeToTray;
    uint32_t refreshIntervalMs;  // 500, 1000, 2000, or 0 (paused)
    int      sortColumn;         // default COL_COMMIT
    bool     sortDescending;     // default true
};

struct LockDiagnostics {
    size_t   arenaBytes;
    bool     arenaLocked;
    bool     hardWsMinEnabled;
    bool     softWsMinEnabled;
    uint32_t peSectionsLocked;
    size_t   peBytesLocked;
    uint32_t integrityRid;
    bool     isLowIntegrity;
    bool     isAdmin;
    bool     hasDebugPriv;
    bool     hasProfilePriv;
};

struct PrevCpuRecord {
    uint32_t pid;
    uint32_t reserved;
    int64_t  createTime;
    uint64_t cpuTotalTicks;
};

// Pre-allocated & VirtualLocked Contiguous Memory Pool (header + trailing rawSnapBuf[])
struct Arena {
    ProcRecord    procs[MAX_PROCS];
    uint32_t      procCount;
    int64_t       frameWallTicks;

    PrevCpuRecord prevCpu[MAX_PROCS];
    uint32_t      prevCount;
    int64_t       prevWallTicks;

    uint16_t      viewIndices[MAX_PROCS];
    uint32_t      viewCount;

    // Performance graph ring buffers (0..1000 permille)
    uint16_t      histPhysPermille[HISTORY_LEN];
    uint16_t      histCommitPermille[HISTORY_LEN];
    uint32_t      histHead;
    uint32_t      histCount;

    // Zero-malloc scratch space for iterative O(N) tree aggregation & tree kill
    int32_t       treeParentIdx[MAX_PROCS];
    int32_t       treeFirstChild[MAX_PROCS];
    int32_t       treeNextSibling[MAX_PROCS];
    int32_t       treeStack[MAX_PROCS];
    uint8_t       treeVisitState[MAX_PROCS];

    HANDLE        killHandles[MAX_PROCS];
    uint64_t      killCommits[MAX_PROCS];

    SysMemStats   latestStats;
    int32_t       topOffenderIdx; // Index in procs[], or -1 if none

    size_t        rawSnapCap;
    uint8_t*      rawSnapBuf;     // Points directly to trailing locked bytes of this same VirtualAlloc block
};

// ============================================================================
// Zero-Malloc Stack String & Number Formatting Helpers
// ============================================================================
inline void CopyWStrTrunc(wchar_t* dst, size_t dstCap, const wchar_t* src, size_t srcLen) noexcept {
    if (!dst || dstCap == 0) return;
    if (!src || srcLen == 0) {
        dst[0] = L'\0';
        return;
    }
    size_t n = (srcLen < dstCap - 1) ? srcLen : (dstCap - 1);
    for (size_t i = 0; i < n; ++i) dst[i] = src[i];
    dst[n] = L'\0';
}

inline void AppendWStr(wchar_t* dst, size_t dstCap, const wchar_t* src) noexcept {
    if (!dst || dstCap == 0 || !src) return;
    size_t i = 0;
    while (i < dstCap && dst[i] != L'\0') ++i;
    if (i >= dstCap - 1) return;
    size_t j = 0;
    while (i < dstCap - 1 && src[j] != L'\0') {
        dst[i++] = src[j++];
    }
    dst[i] = L'\0';
}

inline wchar_t ToLowerAsciiW(wchar_t c) noexcept {
    return (c >= L'A' && c <= L'Z') ? static_cast<wchar_t>(c + (L'a' - L'A')) : c;
}

inline int CompareWStrNoCase(const wchar_t* a, const wchar_t* b) noexcept {
    if (a == b) return 0;
    if (!a) return -1;
    if (!b) return 1;
    while (*a && *b) {
        wchar_t ca = ToLowerAsciiW(*a);
        wchar_t cb = ToLowerAsciiW(*b);
        if (ca != cb) return (ca < cb) ? -1 : 1;
        ++a;
        ++b;
    }
    wchar_t ca = ToLowerAsciiW(*a);
    wchar_t cb = ToLowerAsciiW(*b);
    return (ca == cb) ? 0 : ((ca < cb) ? -1 : 1);
}

inline bool EqualsWStrNoCase(const wchar_t* a, const wchar_t* b) noexcept {
    return CompareWStrNoCase(a, b) == 0;
}

inline bool ContainsWStrNoCase(const wchar_t* haystack, const wchar_t* needle) noexcept {
    if (!needle || needle[0] == L'\0') return true;
    if (!haystack || haystack[0] == L'\0') return false;
    for (size_t i = 0; haystack[i] != L'\0'; ++i) {
        size_t j = 0;
        while (needle[j] != L'\0' && haystack[i + j] != L'\0' &&
               ToLowerAsciiW(haystack[i + j]) == ToLowerAsciiW(needle[j])) {
            ++j;
        }
        if (needle[j] == L'\0') return true;
    }
    return false;
}

inline size_t FormatU64Plain(uint64_t val, wchar_t* out, size_t cap) noexcept {
    if (!out || cap == 0) return 0;
    wchar_t rev[32];
    size_t n = 0;
    do {
        rev[n++] = static_cast<wchar_t>(L'0' + (val % 10));
        val /= 10;
    } while (val > 0 && n < 31);
    size_t written = 0;
    while (n > 0 && written < cap - 1) {
        out[written++] = rev[--n];
    }
    out[written] = L'\0';
    return written;
}

inline size_t FormatU64Commas(uint64_t val, wchar_t* out, size_t cap) noexcept {
    if (!out || cap == 0) return 0;
    wchar_t rev[40];
    size_t n = 0;
    uint32_t group = 0;
    do {
        if (group == 3 && n < 39) {
            rev[n++] = L',';
            group = 0;
        }
        rev[n++] = static_cast<wchar_t>(L'0' + (val % 10));
        val /= 10;
        ++group;
    } while (val > 0 && n < 39);
    size_t written = 0;
    while (n > 0 && written < cap - 1) {
        out[written++] = rev[--n];
    }
    out[written] = L'\0';
    return written;
}

// Formats byte counts cleanly with thousands separators (e.g. "1,420.5 MB" or "640 KB")
inline void FormatMemSmart(uint64_t bytes, wchar_t* out, size_t cap) noexcept {
    if (!out || cap == 0) return;
    out[0] = L'\0';
    if (bytes < 1024ULL * 1024ULL) {
        uint64_t kb = (bytes + 512ULL) / 1024ULL;
        FormatU64Commas(kb, out, cap);
        AppendWStr(out, cap, L" KB");
    } else {
        uint64_t tenthsMB = (bytes * 10ULL + 524288ULL) / (1024ULL * 1024ULL);
        uint64_t wholeMB  = tenthsMB / 10ULL;
        uint64_t fracMB   = tenthsMB % 10ULL;
        FormatU64Commas(wholeMB, out, cap);
        if (wholeMB < 1000ULL) {
            wchar_t tail[8];
            tail[0] = L'.';
            tail[1] = static_cast<wchar_t>(L'0' + fracMB);
            tail[2] = L'\0';
            AppendWStr(out, cap, tail);
        }
        AppendWStr(out, cap, L" MB");
    }
}

// Formats MB integer with commas (e.g. "16,384 MB")
inline void FormatMemMB(uint64_t bytes, wchar_t* out, size_t cap) noexcept {
    if (!out || cap == 0) return;
    uint64_t mb = (bytes + 524288ULL) / (1024ULL * 1024ULL);
    FormatU64Commas(mb, out, cap);
    AppendWStr(out, cap, L" MB");
}

// Formats tenths (permille -> XX.X%)
inline void FormatPermillePct(uint16_t permille, wchar_t* out, size_t cap) noexcept {
    if (!out || cap == 0) return;
    uint32_t whole = permille / 10U;
    uint32_t frac  = permille % 10U;
    FormatU64Plain(whole, out, cap);
    wchar_t tail[8];
    tail[0] = L'.';
    tail[1] = static_cast<wchar_t>(L'0' + frac);
    tail[2] = L'%';
    tail[3] = L'\0';
    AppendWStr(out, cap, tail);
}
