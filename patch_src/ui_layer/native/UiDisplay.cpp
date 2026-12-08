#include "UiDisplay.h"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <QtCore/QCoreApplication>
#include <QtCore/QCryptographicHash>
#include <QtCore/QFile>
#include <QtCore/QThread>
#include <array>
#include <atomic>
#include <cstdint>
#include <cstring>
#include <limits>
#include <utility>

namespace {
static_assert(sizeof(void *) == 8, "此显示层仅支持六十四位客户端。");

constexpr DWORD kImageSize = 0x1798000;
constexpr DWORD kTimestamp = 0x650AC282;
constexpr DWORD kSelfMoveRva = 0x1677558;
constexpr DWORD kRemoteMoveRva = 0x1677574;
constexpr DWORD kMoveImportRva = 0xEE74A8;
constexpr std::array<unsigned char, 6> kSelfMove = {{0xFF,0x15,0x4A,0xFF,0x86,0xFF}};
constexpr std::array<unsigned char, 6> kRemoteMove = {{0xFF,0x15,0x2E,0xFF,0x86,0xFF}};
constexpr unsigned char kPrologue[] = {0x53,0x56,0x57,0x48,0x83,0xEC,0x40,0x48,0x89,0xCB,0x48,0x89,0xD6};
constexpr unsigned char kSelfGuard[] = {
    0x4C,0x89,0xF9,0x48,0x8D,0x54,0x24,0x30,0x66,0xC7,0x44,0x24,0x30,0x00,0x00,
    0xE8,0x3F,0xBC,0xF5,0xFE,0x85,0xC0,0x0F,0x85,0x95,0x00,0x00,0x00,
    0x66,0x44,0x39,0x6C,0x24,0x30,0x0F,0x85,0x89,0x00,0x00,0x00
};
constexpr unsigned char kSelfArguments[] = {0x48,0x89,0xD9,0x48,0x8D,0x54,0x24,0x28};
constexpr unsigned char kRemoteArguments[] = {0x48,0x89,0xD9,0x48,0x89,0xF2};
constexpr char kExpectedFileHash[] = "367a6530be03e8526ad6ebb8743b4ff07944ba1a29ad8f709cedae398aacf1df";
constexpr char kDpiFileHash[] = "32df4e23877e33e43e2ace0b206e16714e2b93b6dae60e0ece2d84a6b6abe256";
constexpr char kProfileFileHash[] = "07a7ffc9a6622884639978193f60d42ba9e95c0c34082d6fd9c47fa7b85c0ad9";

QString g_displayVersion;
std::atomic<QThread *> g_guiThread{nullptr};
DWORD g_ownerThreadId = 0;
unsigned char *g_callSite = nullptr;
void *g_nearJump = nullptr;
std::array<unsigned char, 6> g_installedCall{};
bool g_installed = false;

bool onGuiThread() {
    const auto *application = QCoreApplication::instance();
    return application && QThread::currentThread() == application->thread();
}

bool validVersion(const QString &version) {
    if (version.size() < 5 || version.size() > 48) return false;
    int separators = 0;
    bool hasDigit = false;
    for (const auto character : version) {
        if (character >= QLatin1Char('0') && character <= QLatin1Char('9')) {
            hasDigit = true;
        } else if (character == QLatin1Char('.') && hasDigit && separators < 2) {
            ++separators;
            hasDigit = false;
        } else {
            return false;
        }
    }
    return separators == 2 && hasDigit;
}

bool legacyDisplayPrefix(const QString &text) noexcept {
    if (text.size() < 5) return false;
    const auto *characters = text.constData();
    return characters[0] == QLatin1Char('3') && characters[1] == QLatin1Char('.') &&
        characters[2] == QLatin1Char('6') && characters[3] == QLatin1Char('.') &&
        (characters[4] == QLatin1Char('7') || characters[4] == QLatin1Char('2')) &&
        (text.size() == 5 || characters[5] == QLatin1Char(' '));
}

QString &selfDisplayMove(QString &target, QString &source) noexcept {
    // 到达本调用前，原补丁已经完成本机编号校验和临时 QString 复制。
    // 替换触发共享数据分离；不会写回真实客户端属性，也不处理远端分支。
    try {
        if (QThread::currentThread() == g_guiThread.load(std::memory_order_acquire) &&
            !g_displayVersion.isEmpty() && legacyDisplayPrefix(source)) {
            source.replace(0, 5, g_displayVersion);
        }
    } catch (...) {
        // 显示调整失败时仍完成原生移动赋值，不向原汇编调用方抛出异常。
    }
    return target = std::move(source);
}

bool readableImageRange(const unsigned char *base, DWORD rva, SIZE_T length) {
    if (rva >= kImageSize || length > kImageSize - rva) return false;
    auto cursor = reinterpret_cast<std::uintptr_t>(base + rva);
    const auto end = cursor + length;
    while (cursor < end) {
        MEMORY_BASIC_INFORMATION memory{};
        if (!VirtualQuery(reinterpret_cast<void *>(cursor), &memory, sizeof(memory))) return false;
        if (memory.AllocationBase != base || memory.State != MEM_COMMIT || memory.Type != MEM_IMAGE ||
            (memory.Protect & (PAGE_NOACCESS | PAGE_GUARD)) != 0) return false;
        const DWORD protection = memory.Protect & 0xFF;
        if (protection != PAGE_READONLY && protection != PAGE_READWRITE && protection != PAGE_WRITECOPY &&
            protection != PAGE_EXECUTE_READ && protection != PAGE_EXECUTE_READWRITE && protection != PAGE_EXECUTE_WRITECOPY) return false;
        const auto regionEnd = reinterpret_cast<std::uintptr_t>(memory.BaseAddress) + memory.RegionSize;
        if (regionEnd <= cursor) return false;
        cursor = regionEnd;
    }
    return true;
}

bool knownFile() {
    QFile executable(QCoreApplication::applicationFilePath());
    if (!executable.open(QIODevice::ReadOnly)) return false;
    QCryptographicHash hash(QCryptographicHash::Sha256);
    if(!hash.addData(&executable)) return false;
    const QByteArray actual=hash.result().toHex();
    // 兼容仅修改默认配置选择的已审计主程序；下面的版本展示规则保持原样。
    return actual==QByteArray(kExpectedFileHash) || actual==QByteArray(kDpiFileHash) || actual==QByteArray(kProfileFileHash);
}

bool knownMemory(unsigned char *base, const std::array<unsigned char, 6> &expectedSelfCall) {
    if (!base || !readableImageRange(base, 0, 0x1000)) return false;
    const auto *dos = reinterpret_cast<const IMAGE_DOS_HEADER *>(base);
    if (dos->e_magic != IMAGE_DOS_SIGNATURE || dos->e_lfanew != 0x158) return false;
    const auto *headers = reinterpret_cast<const IMAGE_NT_HEADERS64 *>(base + dos->e_lfanew);
    if (headers->Signature != IMAGE_NT_SIGNATURE || headers->FileHeader.Machine != IMAGE_FILE_MACHINE_AMD64 ||
        headers->FileHeader.TimeDateStamp != kTimestamp || headers->FileHeader.NumberOfSections != 8 ||
        headers->FileHeader.SizeOfOptionalHeader != sizeof(IMAGE_OPTIONAL_HEADER64) ||
        headers->OptionalHeader.Magic != IMAGE_NT_OPTIONAL_HDR64_MAGIC || headers->OptionalHeader.SizeOfImage != kImageSize) return false;
    bool foundSection = false;
    const auto *section = IMAGE_FIRST_SECTION(headers);
    for (WORD index = 0; index < headers->FileHeader.NumberOfSections; ++index) {
        if (std::memcmp(section[index].Name, ".ts3ui", 6) == 0 && section[index].Name[6] == 0) {
            foundSection = section[index].VirtualAddress == 0x1677000 &&
                section[index].Misc.VirtualSize == 590420 && section[index].Characteristics == 0x60000020;
        }
    }
    if (!foundSection || !readableImageRange(base, 0x16774B0, 0xD0) ||
        !readableImageRange(base, kMoveImportRva, sizeof(void *))) return false;
    if (std::memcmp(base + 0x16774B0, kPrologue, sizeof(kPrologue)) != 0 ||
        std::memcmp(base + 0x16774BD, kSelfGuard, sizeof(kSelfGuard)) != 0 ||
        std::memcmp(base + 0x1677550, kSelfArguments, sizeof(kSelfArguments)) != 0 ||
        std::memcmp(base + 0x167756E, kRemoteArguments, sizeof(kRemoteArguments)) != 0 ||
        std::memcmp(base + kSelfMoveRva, expectedSelfCall.data(), expectedSelfCall.size()) != 0 ||
        std::memcmp(base + kRemoteMoveRva, kRemoteMove.data(), kRemoteMove.size()) != 0) return false;
    const HMODULE qtCore = GetModuleHandleW(L"Qt5Core.dll");
    const auto expectedMove = qtCore ? GetProcAddress(qtCore, "??4QString@@QEAAAEAV0@$$QEAV0@@Z") : nullptr;
    return expectedMove && *reinterpret_cast<const FARPROC *>(base + kMoveImportRva) == expectedMove;
}

std::uintptr_t alignUp(std::uintptr_t value, std::uintptr_t alignment) {
    return (value + alignment - 1) & ~(alignment - 1);
}

void *allocateNear(unsigned char *site) {
    SYSTEM_INFO system{};
    GetSystemInfo(&system);
    const auto origin = reinterpret_cast<std::uintptr_t>(site) + 5;
    const auto minimum = reinterpret_cast<std::uintptr_t>(system.lpMinimumApplicationAddress);
    const auto maximum = reinterpret_cast<std::uintptr_t>(system.lpMaximumApplicationAddress);
    constexpr auto range = std::uintptr_t(0x7FFF0000);
    const auto lower = origin > range && origin - range > minimum ? origin - range : minimum;
    const auto upper = origin < maximum - range ? origin + range : maximum;
    const auto granularity = std::uintptr_t(system.dwAllocationGranularity);
    const auto scan = [&](std::uintptr_t begin, std::uintptr_t end) -> void * {
        auto cursor = alignUp(begin, granularity);
        while (cursor < end && end - cursor >= system.dwPageSize) {
            MEMORY_BASIC_INFORMATION memory{};
            if (!VirtualQuery(reinterpret_cast<void *>(cursor), &memory, sizeof(memory))) break;
            const auto regionEnd = reinterpret_cast<std::uintptr_t>(memory.BaseAddress) + memory.RegionSize;
            if (regionEnd <= cursor) break;
            if (memory.State == MEM_FREE) {
                const auto limit = regionEnd < end ? regionEnd : end;
                while (cursor < limit && limit - cursor >= system.dwPageSize) {
                    if (void *allocation = VirtualAlloc(reinterpret_cast<void *>(cursor), system.dwPageSize,
                        MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE)) return allocation;
                    cursor += granularity;
                }
            }
            cursor = alignUp(regionEnd, granularity);
        }
        return nullptr;
    };
    if (void *result = scan(origin, upper)) return result;
    return scan(lower, origin);
}

bool changeCall(unsigned char *site, const std::array<unsigned char, 6> &expected,
                const std::array<unsigned char, 6> &replacement) {
    if (std::memcmp(site, expected.data(), expected.size()) != 0) return false;
    SYSTEM_INFO system{};
    GetSystemInfo(&system);
    const auto pageOffset = reinterpret_cast<std::uintptr_t>(site) % system.dwPageSize;
    if (pageOffset + expected.size() > system.dwPageSize) return false;
    DWORD oldProtection = 0;
    if (!VirtualProtect(site, replacement.size(), PAGE_EXECUTE_READWRITE, &oldProtection)) return false;
    std::memcpy(site, replacement.data(), replacement.size());
    const BOOL flushed = FlushInstructionCache(GetCurrentProcess(), site, replacement.size());
    DWORD ignored = 0;
    if (flushed && VirtualProtect(site, replacement.size(), oldProtection, &ignored)) return true;
    // 出错时仍在同一可写页内恢复原字节；不留下跳向即将释放内存的调用。
    std::memcpy(site, expected.data(), expected.size());
    FlushInstructionCache(GetCurrentProcess(), site, expected.size());
    VirtualProtect(site, expected.size(), oldProtection, &ignored);
    return false;
}
}

namespace MacLightDisplay {
bool installSelfVersion(const QString &version) {
    if (!onGuiThread() || !validVersion(version)) return false;
    try {
        auto *base = reinterpret_cast<unsigned char *>(GetModuleHandleW(nullptr));
        if (!knownFile() || !knownMemory(base, g_installed ? g_installedCall : kSelfMove)) return false;
        if (g_installed) {
            if (g_callSite != base + kSelfMoveRva) return false;
            g_displayVersion = version;
            return true;
        }
        auto *site = base + kSelfMoveRva;
        void *jump = allocateNear(site);
        if (!jump) return false;
        std::array<unsigned char, 14> jumpBytes{{0xFF,0x25,0,0,0,0,0,0,0,0,0,0,0,0}};
        const auto target = reinterpret_cast<std::uintptr_t>(&selfDisplayMove);
        std::memcpy(jumpBytes.data() + 6, &target, sizeof(target));
        std::memcpy(jump, jumpBytes.data(), jumpBytes.size());
        DWORD previous = 0;
        if (!VirtualProtect(jump, jumpBytes.size(), PAGE_EXECUTE_READ, &previous) ||
            !FlushInstructionCache(GetCurrentProcess(), jump, jumpBytes.size())) {
            VirtualFree(jump, 0, MEM_RELEASE);
            return false;
        }
        const auto displacement = reinterpret_cast<std::intptr_t>(jump) - reinterpret_cast<std::intptr_t>(site + 5);
        if (displacement < (std::numeric_limits<std::int32_t>::min)() ||
            displacement > (std::numeric_limits<std::int32_t>::max)()) {
            VirtualFree(jump, 0, MEM_RELEASE);
            return false;
        }
        std::array<unsigned char, 6> redirected{{0xE8,0,0,0,0,0x90}};
        const auto relative = static_cast<std::int32_t>(displacement);
        std::memcpy(redirected.data() + 1, &relative, sizeof(relative));
        g_displayVersion = version;
        g_ownerThreadId = GetCurrentThreadId();
        g_guiThread.store(QThread::currentThread(), std::memory_order_release);
        if (!changeCall(site, kSelfMove, redirected)) {
            g_guiThread.store(nullptr, std::memory_order_release);
            g_ownerThreadId = 0;
            g_displayVersion.clear();
            VirtualFree(jump, 0, MEM_RELEASE);
            return false;
        }
        g_callSite = site;
        g_nearJump = jump;
        g_installedCall = redirected;
        g_installed = true;
        return true;
    } catch (...) {
        return false;
    }
}

void restoreSelfVersion() {
    // 应用析构期间 Qt 实例及线程包装对象可能清理，使用已确认 GUI 线程的系统编号恢复。
    if (!g_installed || GetCurrentThreadId() != g_ownerThreadId) return;
    const bool alreadyRestored = std::memcmp(g_callSite, kSelfMove.data(), kSelfMove.size()) == 0;
    if (!alreadyRestored && !changeCall(g_callSite, g_installedCall, kSelfMove)) return;
    // 安装和恢复都在 GUI 线程，原显示回调不会与此处并发执行。
    g_installed = false;
    g_guiThread.store(nullptr, std::memory_order_release);
    g_ownerThreadId = 0;
    g_displayVersion.clear();
    if (g_nearJump) VirtualFree(g_nearJump, 0, MEM_RELEASE);
    g_nearJump = nullptr;
    g_callSite = nullptr;
    g_installedCall = {};
}
}
