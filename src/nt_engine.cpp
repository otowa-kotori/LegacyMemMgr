#include "nt_engine.h"
#include <psapi.h>
#include <shellapi.h>

namespace {

Arena*                      g_arena       = nullptr;
LockDiagnostics             g_lockDiag    = {};
uint32_t                    g_logicalCpus = 1;
DWORD                       g_selfPid     = 0;
PFN_NtQuerySystemInformation g_pfnNtQuerySystemInformation = nullptr;
PFN_NtSetSystemInformation   g_pfnNtSetSystemInformation   = nullptr;
PFN_NtSuspendProcess         g_pfnNtSuspendProcess         = nullptr;

bool EnablePrivilegeQuietly(HANDLE hToken, const wchar_t* privName) noexcept {
    LUID luid = {};
    if (!LookupPrivilegeValueW(nullptr, privName, &luid)) {
        return false;
    }
    TOKEN_PRIVILEGES tp = {};
    tp.PrivilegeCount           = 1;
    tp.Privileges[0].Luid       = luid;
    tp.Privileges[0].Attributes = SE_PRIVILEGE_ENABLED;
    SetLastError(ERROR_SUCCESS);
    if (!AdjustTokenPrivileges(hToken, FALSE, &tp, sizeof(tp), nullptr, nullptr)) {
        return false;
    }
    return GetLastError() == ERROR_SUCCESS;
}

bool CheckTokenIsElevated() noexcept {
    HANDLE hToken = nullptr;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &hToken)) {
        return false;
    }
    TOKEN_ELEVATION elev = {};
    DWORD cb = 0;
    BOOL ok = GetTokenInformation(hToken, TokenElevation, &elev, sizeof(elev), &cb);
    CloseHandle(hToken);
    return ok && (elev.TokenIsElevated != 0);
}

uint32_t QuerySelfIntegrityRid() noexcept {
    HANDLE hToken = nullptr;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &hToken)) {
        return SECURITY_MANDATORY_MEDIUM_RID;
    }
    alignas(8) uint8_t buf[128] = {};
    DWORD cb = 0;
    uint32_t rid = SECURITY_MANDATORY_MEDIUM_RID;
    if (GetTokenInformation(hToken, TokenIntegrityLevel, buf, sizeof(buf), &cb)) {
        const auto* til = reinterpret_cast<const TOKEN_MANDATORY_LABEL*>(buf);
        if (til->Label.Sid && IsValidSid(til->Label.Sid)) {
            PUCHAR countPtr = GetSidSubAuthorityCount(til->Label.Sid);
            if (countPtr && *countPtr > 0) {
                PDWORD subAuth = GetSidSubAuthority(til->Label.Sid, static_cast<DWORD>(*countPtr - 1));
                if (subAuth) {
                    rid = *subAuth;
                }
            }
        }
    }
    CloseHandle(hToken);
    return rid;
}

void ElevatePriorityAndPrivileges() noexcept {
    SetPriorityClass(GetCurrentProcess(), HIGH_PRIORITY_CLASS);
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_HIGHEST);

    g_lockDiag.integrityRid   = QuerySelfIntegrityRid();
    g_lockDiag.isLowIntegrity = (g_lockDiag.integrityRid < SECURITY_MANDATORY_MEDIUM_RID);
    g_lockDiag.isAdmin        = CheckTokenIsElevated() && !g_lockDiag.isLowIntegrity;

    HANDLE hToken = nullptr;
    if (OpenProcessToken(GetCurrentProcess(), TOKEN_ADJUST_PRIVILEGES | TOKEN_QUERY, &hToken)) {
        g_lockDiag.hasDebugPriv   = EnablePrivilegeQuietly(hToken, SE_DEBUG_NAME);
        EnablePrivilegeQuietly(hToken, SE_INC_BASE_PRIORITY_NAME);
        EnablePrivilegeQuietly(hToken, SE_INCREASE_QUOTA_NAME);
        g_lockDiag.hasProfilePriv = EnablePrivilegeQuietly(hToken, SE_PROF_SINGLE_PROCESS_NAME);
        CloseHandle(hToken);
    }
}

void LockOwnPeImageSections() noexcept {
    HMODULE hMod = GetModuleHandleW(nullptr);
    if (!hMod) return;

    auto* base = reinterpret_cast<uint8_t*>(hMod);
    auto* dos  = reinterpret_cast<const IMAGE_DOS_HEADER*>(base);
    if (dos->e_magic != IMAGE_DOS_SIGNATURE) return;

    auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS64*>(base + dos->e_lfanew);
    if (nt->Signature != IMAGE_NT_SIGNATURE) return;

    const IMAGE_SECTION_HEADER* sec = IMAGE_FIRST_SECTION(nt);
    uint16_t count = nt->FileHeader.NumberOfSections;

    volatile uint8_t sink = 0;
    for (uint16_t i = 0; i < count; ++i) {
        if (sec[i].Characteristics & IMAGE_SCN_MEM_DISCARDABLE) continue;
        size_t vsize = sec[i].Misc.VirtualSize;
        if (vsize == 0) continue;

        // Focus on code & data sections (.text, .rdata, .data, .pdata)
        uint8_t* secAddr = base + sec[i].VirtualAddress;
        for (size_t off = 0; off < vsize; off += 4096) {
            sink ^= secAddr[off];
        }
        sink ^= secAddr[vsize - 1];

        if (VirtualLock(secAddr, vsize)) {
            g_lockDiag.peSectionsLocked++;
            g_lockDiag.peBytesLocked += vsize;
        }
    }
    (void)sink;
}

uint8_t ClassifyProcessProtection(uint32_t pid, const wchar_t* name) noexcept {
    if (pid == 0 || pid == 4 || pid == g_selfPid) {
        return PROT_CRITICAL_SYS;
    }

    static const wchar_t* const kCriticalNames[] = {
        L"Registry",
        L"Memory Compression",
        L"MemCompression",
        L"Secure System",
        L"smss.exe",
        L"csrss.exe",
        L"wininit.exe",
        L"services.exe",
        L"lsass.exe",
        L"winlogon.exe",
        L"fontdrvhost.exe",
        L"LsaIso.exe"
    };
    for (size_t i = 0; i < sizeof(kCriticalNames) / sizeof(kCriticalNames[0]); ++i) {
        if (EqualsWStrNoCase(name, kCriticalNames[i])) {
            return PROT_CRITICAL_SYS;
        }
    }

    static const wchar_t* const kWarnShellNames[] = {
        L"svchost.exe",
        L"dwm.exe",
        L"explorer.exe",
        L"sihost.exe",
        L"taskhostw.exe",
        L"ctfmon.exe",
        L"conhost.exe",
        L"WindowsTerminal.exe"
    };
    for (size_t i = 0; i < sizeof(kWarnShellNames) / sizeof(kWarnShellNames[0]); ++i) {
        if (EqualsWStrNoCase(name, kWarnShellNames[i])) {
            return PROT_WARN_SHELL;
        }
    }

    return PROT_NORMAL;
}

const PrevCpuRecord* FindPrevProcess(const PrevCpuRecord* prevArr, uint32_t prevCount, uint32_t pid, int64_t createTime) noexcept {
    for (uint32_t i = 0; i < prevCount; ++i) {
        if (prevArr[i].pid == pid && prevArr[i].createTime == createTime) {
            return &prevArr[i];
        }
    }
    return nullptr;
}

// O(N) cycle-proof process tree rollups with PID-reuse creation time validation
void ComputeProcessTreeRollups(ProcRecord* procs, uint32_t count) noexcept {
    int32_t* parentIdx   = g_arena->treeParentIdx;
    int32_t* firstChild  = g_arena->treeFirstChild;
    int32_t* nextSibling = g_arena->treeNextSibling;
    int32_t* stack       = g_arena->treeStack;
    uint8_t* visitState  = g_arena->treeVisitState;

    for (uint32_t i = 0; i < count; ++i) {
        parentIdx[i]           = -1;
        firstChild[i]          = -1;
        nextSibling[i]         = -1;
        visitState[i]          = 0;
        procs[i].treeCommitBytes = procs[i].commitBytes;
        procs[i].treeProcCount   = 1;
    }

    // Resolve validated parent index for each process
    for (uint32_t i = 0; i < count; ++i) {
        uint32_t ppid = procs[i].parentPid;
        uint32_t pid  = procs[i].pid;
        if (pid == 0 || ppid == 0 || ppid == pid) continue;

        int32_t bestParent = -1;
        int64_t bestTime   = INT64_MIN;

        for (uint32_t j = 0; j < count; ++j) {
            if (i == j) continue;
            if (procs[j].pid == ppid) {
                // Critical anti-PID-reuse rule: child cannot be created earlier than its parent
                if (procs[i].createTime >= procs[j].createTime && procs[j].createTime >= bestTime) {
                    bestParent = static_cast<int32_t>(j);
                    bestTime   = procs[j].createTime;
                }
            }
        }

        if (bestParent >= 0) {
            // Verify linking i -> bestParent cannot introduce a cycle (even if timestamps match)
            bool cycle = false;
            int32_t cur = bestParent;
            uint32_t hops = 0;
            while (cur >= 0 && hops <= count) {
                if (static_cast<uint32_t>(cur) == i) {
                    cycle = true;
                    break;
                }
                cur = parentIdx[cur];
                ++hops;
            }
            if (!cycle) {
                parentIdx[i]          = bestParent;
                nextSibling[i]        = firstChild[bestParent];
                firstChild[bestParent]= static_cast<int32_t>(i);
            }
        }
    }

    // Iterative post-order traversal across the forest
    for (uint32_t root = 0; root < count; ++root) {
        if (visitState[root] != 0) continue;
        if (parentIdx[root] != -1) continue; // Start from roots first

        int32_t sp = 0;
        stack[sp++] = static_cast<int32_t>(root);
        while (sp > 0) {
            int32_t u = stack[sp - 1];
            if (visitState[u] == 0) {
                visitState[u] = 1; // Entering subtree
                for (int32_t v = firstChild[u]; v != -1; v = nextSibling[v]) {
                    if (visitState[v] == 0 && sp < static_cast<int32_t>(MAX_PROCS)) {
                        stack[sp++] = v;
                    }
                }
            } else {
                --sp;
                if (visitState[u] == 1) {
                    uint64_t sumCommit = procs[u].commitBytes;
                    uint32_t sumCount  = 1;
                    for (int32_t v = firstChild[u]; v != -1; v = nextSibling[v]) {
                        sumCommit += procs[v].treeCommitBytes;
                        sumCount  += procs[v].treeProcCount;
                    }
                    procs[u].treeCommitBytes = sumCommit;
                    procs[u].treeProcCount   = sumCount;
                    visitState[u] = 2; // Completed
                }
            }
        }
    }
}

bool VerifyHandleCreationTime(HANDLE hProc, int64_t expectedCreateTime) noexcept {
    if (expectedCreateTime <= 0) return true;
    FILETIME ftCreate = {}, ftExit = {}, ftKernel = {}, ftUser = {};
    if (!GetProcessTimes(hProc, &ftCreate, &ftExit, &ftKernel, &ftUser)) {
        return false;
    }
    ULARGE_INTEGER uli = {};
    uli.LowPart  = ftCreate.dwLowDateTime;
    uli.HighPart = ftCreate.dwHighDateTime;
    int64_t actual = static_cast<int64_t>(uli.QuadPart);
    // Exact match (allow tiny 1ms tolerance just in case of rounding)
    int64_t diff = (actual >= expectedCreateTime) ? (actual - expectedCreateTime) : (expectedCreateTime - actual);
    return diff <= 10000LL;
}

int CompareProcRecords(const ProcRecord& a, const ProcRecord& b, int sortCol, bool descending) noexcept {
    int cmp = 0;
    switch (sortCol) {
        case COL_NAME:
            cmp = CompareWStrNoCase(a.name, b.name);
            break;
        case COL_PID:
            cmp = (a.pid < b.pid) ? -1 : ((a.pid > b.pid) ? 1 : 0);
            break;
        case COL_PRIVATE_WS:
            cmp = (a.privateWsBytes < b.privateWsBytes) ? -1 : ((a.privateWsBytes > b.privateWsBytes) ? 1 : 0);
            break;
        case COL_WORKING_SET:
            cmp = (a.workingSetBytes < b.workingSetBytes) ? -1 : ((a.workingSetBytes > b.workingSetBytes) ? 1 : 0);
            break;
        case COL_COMMIT:
            cmp = (a.commitBytes < b.commitBytes) ? -1 : ((a.commitBytes > b.commitBytes) ? 1 : 0);
            break;
        case COL_TREE_COMMIT:
            cmp = (a.treeCommitBytes < b.treeCommitBytes) ? -1 : ((a.treeCommitBytes > b.treeCommitBytes) ? 1 : 0);
            break;
        case COL_CPU:
            cmp = (a.cpuPermille < b.cpuPermille) ? -1 : ((a.cpuPermille > b.cpuPermille) ? 1 : 0);
            break;
        case COL_THREADS:
            cmp = (a.threads < b.threads) ? -1 : ((a.threads > b.threads) ? 1 : 0);
            break;
        default:
            cmp = (a.commitBytes < b.commitBytes) ? -1 : ((a.commitBytes > b.commitBytes) ? 1 : 0);
            break;
    }

    if (cmp == 0) {
        // Deterministic tie-breaker by Commit descending then PID ascending
        if (a.commitBytes != b.commitBytes) {
            return (a.commitBytes > b.commitBytes) ? -1 : 1;
        }
        return (a.pid < b.pid) ? -1 : ((a.pid > b.pid) ? 1 : 0);
    }
    return descending ? -cmp : cmp;
}

// In-place ShellSort (zero recursion, zero heap allocation, fast O(N^1.25) for N <= 4096)
void SortViewIndices(const ProcRecord* procs, uint16_t* indices, uint32_t count, int sortCol, bool descending) noexcept {
    if (count < 2) return;
    static const uint32_t kGaps[] = { 1750, 701, 301, 132, 57, 23, 10, 4, 1 };
    for (size_t g = 0; g < sizeof(kGaps) / sizeof(kGaps[0]); ++g) {
        uint32_t gap = kGaps[g];
        if (gap >= count) continue;
        for (uint32_t i = gap; i < count; ++i) {
            uint16_t temp = indices[i];
            uint32_t j = i;
            while (j >= gap && CompareProcRecords(procs[temp], procs[indices[j - gap]], sortCol, descending) < 0) {
                indices[j] = indices[j - gap];
                j -= gap;
            }
            indices[j] = temp;
        }
    }
}

} // namespace

bool InitNtEngine() {
    g_selfPid = GetCurrentProcessId();

    SYSTEM_INFO si = {};
    GetSystemInfo(&si);
    g_logicalCpus = (si.dwNumberOfProcessors > 0) ? si.dwNumberOfProcessors : 1;

    // Resolve ntdll functions from already-mapped ntdll.dll (zero disk I/O)
    HMODULE hNtdll = GetModuleHandleW(L"ntdll.dll");
    if (!hNtdll) return false;

    g_pfnNtQuerySystemInformation = reinterpret_cast<PFN_NtQuerySystemInformation>(
        GetProcAddress(hNtdll, "NtQuerySystemInformation"));
    g_pfnNtSetSystemInformation = reinterpret_cast<PFN_NtSetSystemInformation>(
        GetProcAddress(hNtdll, "NtSetSystemInformation"));
    g_pfnNtSuspendProcess = reinterpret_cast<PFN_NtSuspendProcess>(
        GetProcAddress(hNtdll, "NtSuspendProcess"));

    if (!g_pfnNtQuerySystemInformation) return false;

    ElevatePriorityAndPrivileges();

    // Probe current host snapshot size once at startup so our locked Arena always has >= 512 KB headroom
    ULONG initialReq = 0;
    g_pfnNtQuerySystemInformation(SystemProcessInformationClass, nullptr, 0, &initialReq);
    size_t snapCap = MIN_RAW_SNAP_BUF_SIZE;
    size_t withHeadroom = static_cast<size_t>(initialReq) + (512ULL * 1024ULL);
    if (withHeadroom > snapCap) {
        snapCap = (withHeadroom + 65535ULL) & ~static_cast<size_t>(65535ULL);
    }

    const size_t headerAligned = (sizeof(Arena) + 63ULL) & ~static_cast<size_t>(63ULL);
    const size_t arenaSize     = headerAligned + snapCap;

    // Allocate single contiguous Arena
    g_arena = static_cast<Arena*>(VirtualAlloc(nullptr, arenaSize, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE));
    if (!g_arena) return false;
    g_lockDiag.arenaBytes = arenaSize;

    // Explicit page touch across entire Arena so physical frames are faulted in immediately
    auto* rawBytes = reinterpret_cast<volatile uint8_t*>(g_arena);
    for (size_t off = 0; off < arenaSize; off += 4096) {
        rawBytes[off] = 0;
    }
    rawBytes[arenaSize - 1] = 0;

    g_arena->rawSnapCap     = snapCap;
    g_arena->rawSnapBuf     = reinterpret_cast<uint8_t*>(g_arena) + headerAligned;
    g_arena->topOffenderIdx = -1;

    // Expand working set quota so VirtualLock succeeds for both Arena and PE image sections
    const SIZE_T minWs = arenaSize + (2ULL * 1024ULL * 1024ULL);
    const SIZE_T maxWs = arenaSize + (20ULL * 1024ULL * 1024ULL);
    if (SetProcessWorkingSetSizeEx(GetCurrentProcess(), minWs, maxWs, QUOTA_LIMITS_HARDWS_MIN_ENABLE)) {
        g_lockDiag.hardWsMinEnabled = true;
        g_lockDiag.softWsMinEnabled = true;
    } else if (SetProcessWorkingSetSizeEx(GetCurrentProcess(), minWs, maxWs, 0)) {
        g_lockDiag.softWsMinEnabled = true;
    }

    // Lock Arena and own PE sections into physical RAM
    if (VirtualLock(g_arena, arenaSize)) {
        g_lockDiag.arenaLocked = true;
    }
    LockOwnPeImageSections();

    return true;
}

void ShutdownNtEngine() {
    if (g_arena) {
        VirtualUnlock(g_arena, g_lockDiag.arenaBytes);
        VirtualFree(g_arena, 0, MEM_RELEASE);
        g_arena = nullptr;
    }
}

Arena* GetArena() noexcept {
    return g_arena;
}

const LockDiagnostics& GetLockDiagnostics() noexcept {
    return g_lockDiag;
}

uint32_t GetLogicalProcessorCount() noexcept {
    return g_logicalCpus;
}

bool SampleSystemSnapshot() {
    if (!g_arena || !g_pfnNtQuerySystemInformation) return false;

    // 1. Global memory status & performance counters (pure kernel state reads)
    MEMORYSTATUSEX ms = {};
    ms.dwLength = sizeof(ms);
    GlobalMemoryStatusEx(&ms);

    PERFORMANCE_INFORMATION pi = {};
    pi.cb = sizeof(pi);
    GetPerformanceInfo(&pi, sizeof(pi));

    const uint64_t pageSize = (pi.PageSize > 0) ? static_cast<uint64_t>(pi.PageSize) : 4096ULL;

    SysMemStats& st = g_arena->latestStats;
    st.totalPhysBytes      = ms.ullTotalPhys;
    st.availPhysBytes      = ms.ullAvailPhys;
    st.usedPhysBytes       = (ms.ullTotalPhys > ms.ullAvailPhys) ? (ms.ullTotalPhys - ms.ullAvailPhys) : 0;
    st.systemCacheBytes    = static_cast<uint64_t>(pi.SystemCache) * pageSize;
    st.commitTotalBytes    = static_cast<uint64_t>(pi.CommitTotal) * pageSize;
    st.commitLimitBytes    = static_cast<uint64_t>(pi.CommitLimit) * pageSize;
    st.commitPeakBytes     = static_cast<uint64_t>(pi.CommitPeak) * pageSize;
    st.kernelPagedBytes    = static_cast<uint64_t>(pi.KernelPaged) * pageSize;
    st.kernelNonPagedBytes = static_cast<uint64_t>(pi.KernelNonpaged) * pageSize;
    st.totalHandles        = pi.HandleCount;
    st.totalThreads        = pi.ThreadCount;
    st.totalProcesses      = pi.ProcessCount;

    if (st.totalPhysBytes > 0) {
        uint64_t pm = (st.usedPhysBytes * 1000ULL + st.totalPhysBytes / 2ULL) / st.totalPhysBytes;
        if (pm > 1000ULL) pm = 1000ULL;
        st.physUsedPermille = static_cast<uint16_t>(pm);
        st.physUsedPct      = static_cast<uint32_t>((st.usedPhysBytes * 100ULL + st.totalPhysBytes / 2ULL) / st.totalPhysBytes);
        if (st.physUsedPct > 100U) st.physUsedPct = 100U;
    }
    if (st.commitLimitBytes > 0) {
        uint64_t cm = (st.commitTotalBytes * 1000ULL + st.commitLimitBytes / 2ULL) / st.commitLimitBytes;
        if (cm > 1000ULL) cm = 1000ULL;
        st.commitUsedPermille = static_cast<uint16_t>(cm);
        st.commitUsedPct      = static_cast<uint32_t>((st.commitTotalBytes * 100ULL + st.commitLimitBytes / 2ULL) / st.commitLimitBytes);
        if (st.commitUsedPct > 100U) st.commitUsedPct = 100U;
    }

    // Record history ring buffer
    uint32_t hIdx = g_arena->histHead;
    g_arena->histPhysPermille[hIdx]   = st.physUsedPermille;
    g_arena->histCommitPermille[hIdx] = st.commitUsedPermille;
    g_arena->histHead = (hIdx + 1U) % HISTORY_LEN;
    if (g_arena->histCount < HISTORY_LEN) {
        g_arena->histCount++;
    }

    // 2. Single NtQuerySystemInformation(SystemProcessInformation) call into locked rawSnapBuf
    ULONG retLen = 0;
    NTSTATUS status = g_pfnNtQuerySystemInformation(
        SystemProcessInformationClass,
        g_arena->rawSnapBuf,
        static_cast<ULONG>(g_arena->rawSnapCap),
        &retLen);

    if (status < 0) {
        return false;
    }

    FILETIME ftNow = {};
    GetSystemTimeAsFileTime(&ftNow);
    ULARGE_INTEGER uliNow = {};
    uliNow.LowPart  = ftNow.dwLowDateTime;
    uliNow.HighPart = ftNow.dwHighDateTime;
    const int64_t nowWallTicks = static_cast<int64_t>(uliNow.QuadPart);

    // Save previous frame's compact CPU records before overwriting procs[]
    const uint32_t oldCount = g_arena->procCount;
    for (uint32_t i = 0; i < oldCount; ++i) {
        g_arena->prevCpu[i].pid           = g_arena->procs[i].pid;
        g_arena->prevCpu[i].reserved      = 0;
        g_arena->prevCpu[i].createTime    = g_arena->procs[i].createTime;
        g_arena->prevCpu[i].cpuTotalTicks = g_arena->procs[i].cpuTotalTicks;
    }
    g_arena->prevCount     = oldCount;
    g_arena->prevWallTicks = g_arena->frameWallTicks;

    const PrevCpuRecord* prevProcs = g_arena->prevCpu;
    const uint32_t prevCount       = g_arena->prevCount;
    const int64_t prevWallTicks    = g_arena->prevWallTicks;
    const int64_t wallDelta        = (prevCount > 0 && nowWallTicks > prevWallTicks) ? (nowWallTicks - prevWallTicks) : 0;

    ProcRecord* currProcs = g_arena->procs;
    uint32_t count = 0;

    st.selfPrivateBytes    = 0;
    st.selfWorkingSetBytes = 0;

    const size_t snapCap = g_arena->rawSnapCap;
    size_t offset = 0;
    while (offset + sizeof(SYSTEM_PROCESS_INFORMATION_FULL) <= snapCap && count < MAX_PROCS) {
        const auto* spi = reinterpret_cast<const SYSTEM_PROCESS_INFORMATION_FULL*>(g_arena->rawSnapBuf + offset);

        ProcRecord& rec = currProcs[count];
        rec.pid             = static_cast<uint32_t>(reinterpret_cast< uintptr_t >(spi->UniqueProcessId));
        rec.parentPid       = static_cast<uint32_t>(reinterpret_cast< uintptr_t >(spi->InheritedFromUniqueProcessId));
        rec.sessionId       = spi->SessionId;
        rec.threads         = spi->NumberOfThreads;
        rec.handles         = spi->HandleCount;
        rec.createTime      = spi->CreateTime.QuadPart;
        rec.cpuTotalTicks   = static_cast<uint64_t>(spi->KernelTime.QuadPart + spi->UserTime.QuadPart);
        rec.workingSetBytes = static_cast<uint64_t>(spi->WorkingSetSize);
        rec.privateWsBytes  = (spi->WorkingSetPrivateSize.QuadPart > 0)
                                ? static_cast<uint64_t>(spi->WorkingSetPrivateSize.QuadPart)
                                : 0ULL;
        rec.commitBytes     = (spi->PrivatePageCount > 0)
                                ? static_cast<uint64_t>(spi->PrivatePageCount)
                                : static_cast<uint64_t>(spi->PagefileUsage);
        rec.treeCommitBytes = rec.commitBytes;
        rec.treeProcCount   = 1;
        rec.cpuPermille     = 0;
        rec.reserved        = 0;

        if (rec.pid == 0 || !spi->ImageName.Buffer || spi->ImageName.Length == 0) {
            CopyWStrTrunc(rec.name, 64, (rec.pid == 0) ? L"System Idle Process" : L"System", 32);
        } else {
            size_t charLen = spi->ImageName.Length / sizeof(wchar_t);
            CopyWStrTrunc(rec.name, 64, spi->ImageName.Buffer, charLen);
        }

        rec.protectionLevel = ClassifyProcessProtection(rec.pid, rec.name);

        if (rec.pid == g_selfPid) {
            st.selfPrivateBytes    = rec.commitBytes;
            st.selfWorkingSetBytes = rec.workingSetBytes;
        }

        // Compute CPU% delta (skip System Idle Process PID 0 so it doesn't distort active CPU ranking)
        if (rec.pid != 0 && wallDelta > 0) {
            const PrevCpuRecord* prev = FindPrevProcess(prevProcs, prevCount, rec.pid, rec.createTime);
            if (prev && rec.cpuTotalTicks >= prev->cpuTotalTicks) {
                uint64_t dProc = rec.cpuTotalTicks - prev->cpuTotalTicks;
                uint64_t denom = static_cast<uint64_t>(wallDelta) * static_cast<uint64_t>(g_logicalCpus);
                if (denom > 0) {
                    uint64_t permille = (dProc * 1000ULL + denom / 2ULL) / denom;
                    if (permille > 1000ULL) permille = 1000ULL;
                    rec.cpuPermille = static_cast<uint16_t>(permille);
                }
            }
        }

        ++count;
        if (spi->NextEntryOffset == 0) break;
        offset += spi->NextEntryOffset;
    }

    // 3. O(N) Tree Commit & Subtree Process Count Aggregation
    ComputeProcessTreeRollups(currProcs, count);

    // 4. Identify Top Offender among PROT_NORMAL processes (ranked by treeCommitBytes)
    int32_t bestOffender = -1;
    uint64_t bestMetric  = 0;
    for (uint32_t i = 0; i < count; ++i) {
        if (currProcs[i].protectionLevel != PROT_NORMAL) continue;
        if (currProcs[i].treeCommitBytes > bestMetric) {
            bestMetric   = currProcs[i].treeCommitBytes;
            bestOffender = static_cast<int32_t>(i);
        }
    }

    g_arena->procCount      = count;
    g_arena->frameWallTicks = nowWallTicks;
    g_arena->topOffenderIdx = bestOffender;
    st.totalProcesses       = count;

    return true;
}

void RebuildProcessView(const wchar_t* filterSubstr, int sortCol, bool descending) {
    if (!g_arena) return;
    const ProcRecord* procs   = g_arena->procs;
    const uint32_t totalCount = g_arena->procCount;

    uint32_t vCount = 0;
    const bool hasFilter = (filterSubstr && filterSubstr[0] != L'\0');

    for (uint32_t i = 0; i < totalCount; ++i) {
        if (hasFilter) {
            if (!ContainsWStrNoCase(procs[i].name, filterSubstr)) {
                // Also allow matching PID decimal text if user typed digits
                wchar_t pidBuf[16];
                FormatU64Plain(procs[i].pid, pidBuf, 16);
                if (!ContainsWStrNoCase(pidBuf, filterSubstr)) {
                    continue;
                }
            }
        }
        g_arena->viewIndices[vCount++] = static_cast<uint16_t>(i);
    }

    SortViewIndices(procs, g_arena->viewIndices, vCount, sortCol, descending);
    g_arena->viewCount = vCount;
}

KillResult KillSingleProcess(uint32_t pid, int64_t expectedCreateTime, uint8_t protectionLevel) {
    KillResult res = {};
    if (protectionLevel == PROT_CRITICAL_SYS || pid == 0 || pid == 4 || pid == g_selfPid) {
        res.blockedProtected = true;
        return res;
    }

    // Look up approx commit bytes from current snapshot
    uint64_t approxBytes = 0;
    if (g_arena) {
        const ProcRecord* procs = g_arena->procs;
        uint32_t count          = g_arena->procCount;
        for (uint32_t i = 0; i < count; ++i) {
            if (procs[i].pid == pid && procs[i].createTime == expectedCreateTime) {
                if (procs[i].protectionLevel == PROT_CRITICAL_SYS) {
                    res.blockedProtected = true;
                    return res;
                }
                approxBytes = procs[i].commitBytes;
                break;
            }
        }
    }

    HANDLE hProc = OpenProcess(PROCESS_TERMINATE | PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!hProc) {
        res.lastWin32Error = GetLastError();
        return res;
    }

    if (!VerifyHandleCreationTime(hProc, expectedCreateTime)) {
        CloseHandle(hProc);
        res.pidReusedMismatch = true;
        return res;
    }

    if (TerminateProcess(hProc, 1)) {
        res.success          = true;
        res.killedCount      = 1;
        res.approxFreedBytes = approxBytes;
    } else {
        res.lastWin32Error = GetLastError();
    }
    CloseHandle(hProc);
    return res;
}

KillResult KillProcessTree(uint32_t rootPid, int64_t expectedCreateTime) {
    KillResult res = {};
    if (!g_arena || rootPid == 0 || rootPid == 4 || rootPid == g_selfPid) {
        res.blockedProtected = true;
        return res;
    }

    const ProcRecord* procs = g_arena->procs;
    const uint32_t count    = g_arena->procCount;

    int32_t rootIdx = -1;
    for (uint32_t i = 0; i < count; ++i) {
        if (procs[i].pid == rootPid && procs[i].createTime == expectedCreateTime) {
            rootIdx = static_cast<int32_t>(i);
            break;
        }
    }
    if (rootIdx < 0) {
        res.pidReusedMismatch = true;
        return res;
    }
    if (procs[rootIdx].protectionLevel == PROT_CRITICAL_SYS) {
        res.blockedProtected = true;
        return res;
    }

    // Collect root + all validated descendants via iterative DFS using Arena scratch
    uint8_t* collected = g_arena->treeVisitState;
    int32_t* stack     = g_arena->treeStack;
    for (uint32_t i = 0; i < count; ++i) collected[i] = 0;

    int32_t sp = 0;
    stack[sp++]        = rootIdx;
    collected[rootIdx] = 1;

    uint32_t targetIndicesCount = 0;
    // Reuse treeParentIdx temporarily to store ordered target node indices
    int32_t* targetList = g_arena->treeParentIdx;

    while (sp > 0) {
        int32_t u = stack[--sp];
        if (procs[u].protectionLevel != PROT_CRITICAL_SYS) {
            targetList[targetIndicesCount++] = u;
        }
        uint32_t uPid    = procs[u].pid;
        int64_t  uCreate = procs[u].createTime;
        for (uint32_t v = 0; v < count; ++v) {
            if (collected[v]) continue;
            if (procs[v].pid != uPid && procs[v].parentPid == uPid && procs[v].createTime >= uCreate) {
                collected[v] = 1;
                if (sp < static_cast<int32_t>(MAX_PROCS)) {
                    stack[sp++] = static_cast<int32_t>(v);
                }
            }
        }
    }

    // Open handles & validate creation times first
    HANDLE*   handles = g_arena->killHandles;
    uint64_t* commits = g_arena->killCommits;
    uint32_t  opened  = 0;

    for (uint32_t i = 0; i < targetIndicesCount; ++i) {
        const ProcRecord& rec = procs[targetList[i]];
        HANDLE h = OpenProcess(
            PROCESS_TERMINATE | PROCESS_SUSPEND_RESUME | PROCESS_QUERY_LIMITED_INFORMATION,
            FALSE, rec.pid);
        if (!h) {
            h = OpenProcess(PROCESS_TERMINATE | PROCESS_QUERY_LIMITED_INFORMATION, FALSE, rec.pid);
        }
        if (!h) {
            res.lastWin32Error = GetLastError();
            continue;
        }
        if (!VerifyHandleCreationTime(h, rec.createTime)) {
            CloseHandle(h);
            continue;
        }
        handles[opened] = h;
        commits[opened] = rec.commitBytes;
        ++opened;
    }

    // Freeze entire tree first so watchdog parents cannot respawn children
    if (g_pfnNtSuspendProcess) {
        for (uint32_t i = 0; i < opened; ++i) {
            g_pfnNtSuspendProcess(handles[i]);
        }
    }

    // Terminate all collected processes & close handles
    for (uint32_t i = 0; i < opened; ++i) {
        if (TerminateProcess(handles[i], 1)) {
            res.killedCount++;
            res.approxFreedBytes += commits[i];
        } else {
            res.lastWin32Error = GetLastError();
        }
        CloseHandle(handles[i]);
    }

    res.success = (res.killedCount > 0);
    return res;
}

bool TrimSingleProcessWorkingSet(uint32_t pid) {
    if (pid == 0 || pid == 4 || pid == g_selfPid) return false;
    HANDLE hProc = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION | PROCESS_SET_QUOTA, FALSE, pid);
    if (!hProc) return false;
    BOOL ok = EmptyWorkingSet(hProc);
    CloseHandle(hProc);
    return ok != FALSE;
}

TrimResult TrimAllWorkingSets() {
    TrimResult tr = {};
    if (!g_arena) return tr;

    MEMORYSTATUSEX msBefore = {};
    msBefore.dwLength = sizeof(msBefore);
    GlobalMemoryStatusEx(&msBefore);

    const ProcRecord* procs = g_arena->procs;
    const uint32_t count    = g_arena->procCount;

    for (uint32_t i = 0; i < count; ++i) {
        uint32_t pid = procs[i].pid;
        if (pid == 0 || pid == 4 || pid == g_selfPid) continue;
        HANDLE hProc = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION | PROCESS_SET_QUOTA, FALSE, pid);
        if (hProc) {
            if (EmptyWorkingSet(hProc)) {
                tr.trimmedProcessCount++;
            }
            CloseHandle(hProc);
        }
    }

    // If elevated with SeProfileSingleProcessPrivilege, also ask kernel memory manager to empty WS & purge low-priority standby
    if (g_pfnNtSetSystemInformation && g_lockDiag.hasProfilePriv) {
        SYSTEM_MEMORY_LIST_COMMAND cmdEmpty = MemoryEmptyWorkingSets;
        g_pfnNtSetSystemInformation(SystemMemoryListInformationClass, &cmdEmpty, sizeof(cmdEmpty));

        SYSTEM_MEMORY_LIST_COMMAND cmdStandby = MemoryPurgeLowPriorityStandbyList;
        if (g_pfnNtSetSystemInformation(SystemMemoryListInformationClass, &cmdStandby, sizeof(cmdStandby)) >= 0) {
            tr.purgedStandbyList = true;
        }
    }

    MEMORYSTATUSEX msAfter = {};
    msAfter.dwLength = sizeof(msAfter);
    GlobalMemoryStatusEx(&msAfter);

    tr.availPhysDeltaBytes = static_cast<int64_t>(msAfter.ullAvailPhys) - static_cast<int64_t>(msBefore.ullAvailPhys);
    return tr;
}

bool OpenProcessImageDirectory(HWND hwndOwner, uint32_t pid) {
    if (pid == 0 || pid == 4) return false;
    HANDLE hProc = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!hProc) return false;

    wchar_t imgPath[MAX_PATH * 2];
    DWORD cch = static_cast<DWORD>(sizeof(imgPath) / sizeof(imgPath[0]));
    BOOL ok = QueryFullProcessImageNameW(hProc, 0, imgPath, &cch);
    CloseHandle(hProc);
    if (!ok || cch == 0) return false;

    wchar_t params[MAX_PATH * 2 + 16];
    params[0] = L'\0';
    AppendWStr(params, sizeof(params) / sizeof(params[0]), L"/select,\"");
    AppendWStr(params, sizeof(params) / sizeof(params[0]), imgPath);
    AppendWStr(params, sizeof(params) / sizeof(params[0]), L"\"");

    SHELLEXECUTEINFOW sei = {};
    sei.cbSize       = sizeof(sei);
    sei.fMask        = SEE_MASK_FLAG_NO_UI;
    sei.hwnd         = hwndOwner;
    sei.lpVerb       = L"open";
    sei.lpFile       = L"explorer.exe";
    sei.lpParameters = params;
    sei.nShow        = SW_SHOWNORMAL;
    return ShellExecuteExW(&sei) != FALSE;
}

bool RelaunchAsAdministrator(HWND hwndOwner) {
    wchar_t selfPath[MAX_PATH * 2];
    DWORD len = GetModuleFileNameW(nullptr, selfPath, static_cast<DWORD>(sizeof(selfPath) / sizeof(selfPath[0])));
    if (len == 0 || len >= sizeof(selfPath) / sizeof(selfPath[0])) return false;

    // If the .exe file itself inherited a Low Mandatory Level NTFS label, fix its label via icacls first
    // so Windows CreateProcess will not clamp the relaunched process back to Low IL.
    if (g_lockDiag.isLowIntegrity) {
        wchar_t fixArgs[MAX_PATH * 2 + 64] = L"\"";
        AppendWStr(fixArgs, sizeof(fixArgs) / sizeof(fixArgs[0]), selfPath);
        AppendWStr(fixArgs, sizeof(fixArgs) / sizeof(fixArgs[0]), L"\" /setintegritylevel Medium");

        SHELLEXECUTEINFOW seiFix = {};
        seiFix.cbSize       = sizeof(seiFix);
        seiFix.fMask        = SEE_MASK_NOCLOSEPROCESS;
        seiFix.hwnd         = hwndOwner;
        seiFix.lpVerb       = L"runas";
        seiFix.lpFile       = L"icacls.exe";
        seiFix.lpParameters = fixArgs;
        seiFix.nShow        = SW_HIDE;
        if (ShellExecuteExW(&seiFix) && seiFix.hProcess) {
            WaitForSingleObject(seiFix.hProcess, 3000);
            CloseHandle(seiFix.hProcess);
        }
    }

    SHELLEXECUTEINFOW sei = {};
    sei.cbSize       = sizeof(sei);
    sei.hwnd         = hwndOwner;
    sei.lpVerb       = L"runas";
    sei.lpFile       = selfPath;
    sei.lpParameters = L"--relaunch";
    sei.nShow        = SW_SHOWNORMAL;
    return ShellExecuteExW(&sei) != FALSE;
}
