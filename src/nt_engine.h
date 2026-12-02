#pragma once

#include "mem_types.h"

struct KillResult {
    bool     success;
    bool     blockedProtected;
    bool     pidReusedMismatch;
    uint32_t killedCount;
    uint64_t approxFreedBytes;
    DWORD    lastWin32Error;
};

struct TrimResult {
    uint32_t trimmedProcessCount;
    bool     purgedStandbyList;
    int64_t  availPhysDeltaBytes;
};

// Startup initialization: elevate priority/privileges, VirtualAlloc Arena, touch pages, VirtualLock Arena + PE
bool InitNtEngine();
void ShutdownNtEngine();

Arena* GetArena() noexcept;
const LockDiagnostics& GetLockDiagnostics() noexcept;
uint32_t GetLogicalProcessorCount() noexcept;

// Single-syscall kernel process snapshot + memory metrics + O(N) process tree rollups
bool SampleSystemSnapshot();

// Zero-malloc filtering and sorting of active process frame into Arena::viewIndices
void RebuildProcessView(const wchar_t* filterSubstr, int sortCol, bool descending);

// Termination & memory reclamation actions
KillResult KillSingleProcess(uint32_t pid, int64_t expectedCreateTime, uint8_t protectionLevel);
KillResult KillProcessTree(uint32_t rootPid, int64_t expectedCreateTime);
bool TrimSingleProcessWorkingSet(uint32_t pid);
TrimResult TrimAllWorkingSets();

// User-initiated shell helpers (never called on hot timer path)
bool OpenProcessImageDirectory(HWND hwndOwner, uint32_t pid);
bool RelaunchAsAdministrator(HWND hwndOwner);
