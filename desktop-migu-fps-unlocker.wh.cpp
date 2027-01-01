// ==WindhawkMod==
// @id              desktop-migu-fps-unlocker
// @name            Desktop Migu FPS Unlocker & Limiter
// @description     Change Desktop Migu's frame rate to any desired FPS with smooth animation interpolation, high-FPS window tracking, and VSync unlock (made by Gemini 4 Neon)
// @version         1.1.0
// @author          harunadev
// @include         Desktop Migu.exe
// @include         migu.exe
// @architecture    x86-64
// @compilerOptions -ld3d11 -ldxgi -luser32 -lkernel32 -luuid
// ==/WindhawkMod==

// ==WindhawkModReadme==
/*
# Desktop Migu FPS Unlocker & Limiter
Overrides Desktop Migu's rendering and window-tracking frame rate to any
desired target FPS (higher or lower than default).

> This mod is made by Gemini 4 Neon.

## Disclaimer

- **Power & Resource Consumption:** Enabling a custom FPS higher than Desktop
  Migu's default (along with smooth animation interpolation and high-FPS window
  tracking) will increase CPU, GPU, and power consumption—especially on laptops
  or battery-powered devices. Choose a reasonable Target FPS or lower it when
  on battery.
- **Compatibility with Future Updates:** This mod relies on runtime hooks and
  binary pattern matching for Desktop Migu's internals. Newer updates to
  Desktop Migu may break this mod or cause unexpected behavior until the mod is
  updated; if issues occur after an update, disable this mod in Windhawk.
- **Native Feature Overlap:** Some features provided by this mod (such as
  higher frame rates, smoother animation, or faster window tracking) may be
  implemented natively in Desktop Migu in the future. Keep an eye on Desktop
  Migu's updates and release notes, and disable or uninstall this mod if it
  becomes unnecessary.

## What this mod does

- **Custom Target FPS:** Overrides the internal wake intervals and paces
  window redraws to your exact desired FPS (e.g. 30, 60, 120, 144, 165, 240, or
  even lower values like 10–15 FPS to save power).
- **Smooth Animation Interpolation (optional, enabled by default):** When Target
  FPS is above 20, interpolates Migu's 3D skinned mesh, blink, fringe, and mouth
  between 20 Hz keyframes and displays her live 120 Hz physics mesh during
  direct interactions (dragging, falling, pulling twin-tails, pressing,
  brushing) — keeping animation speed, physics, audio, and lip-sync 100%
  identical to stock.
- **High-FPS Window Tracking (optional, enabled by default):** Raises
  `Desktop::scan()`'s 50 ms (20 FPS) window-tracking interval on Windows to
  match your Target FPS so Migu stays smoothly locked to moving windows she
  sits or walks on.
- **VSync Unlock (optional, enabled by default):** Overrides DXGI SwapChain
  `Present`/`Present1` sync interval to `0` so your Target FPS isn't capped by
  your monitor's refresh rate. DirectComposition remains composited by DWM
  without screen tearing.
- **Fullscreen & Idle Power Saving:** Automatically stops injecting extra
  redraws whenever Desktop Migu hides for fullscreen apps or occlusion, and
  keeps the 300 ms fullscreen poll interval untouched.

Settings update live without needing to restart Desktop Migu.

## How Desktop Migu's timing works

Out of the box, Desktop Migu uses four separate frame-rate limits:
1. **Cel animation rate (20 FPS / 50 ms):** Character animation poses, voice
   lip-sync, and comic doodles advance at a fixed 20 Hz simulation clock.
2. **Event-loop wake intervals (60 Hz idle / 120 Hz dragging):** The desktop
   overlay wakes at 60 Hz normally and 120 Hz while chasing a cursor/window.
3. **Window-tracking scan rate (20 FPS / 50 ms on Windows):** `Desktop::scan()`
   only polls window positions every 50 ms while Migu sits/walks/jumps around
   windows (and every 200 ms on the desktop floor), making her lag behind a
   window you drag.
4. **DXGI VSync (`PresentMode::Fifo`):** `IDXGISwapChain::Present(1, 0)` caps
   presentation to the display's refresh rate.
*/
// ==/WindhawkModReadme==

// ==WindhawkModSettings==
/*
- TargetFps: 120
  $name: Target FPS
  $description: >-
    Desired FPS for Desktop Migu (1-1000, e.g. 30, 60, 120, 144, 165, 240).
    Set to 0 to disable the FPS override and restore default behavior.
- SmoothAnimation: true
  $name: Smooth animation interpolation
  $description: >-
    Smoothly interpolate Migu's 20 FPS cel animation between frames and use the
    live 120 Hz physics mesh while dragging, falling, or pulling twin-tails.
    Keeps animation speed, physics, and voice lip-sync timing unchanged.
- HighFpsWindowTracking: true
  $name: High-FPS window tracking
  $description: >-
    Raises the Windows window-position polling rate in Desktop::scan() (normally
    capped at 20 FPS / 50 ms) to match Target FPS so Migu moves smoothly when
    sitting or walking on a window you drag.
- DisableVsync: true
  $name: Unlock VSync
  $description: >-
    Forces DXGI SwapChain Present sync interval to 0 so Target FPS is not
    capped by your monitor's refresh rate (DirectComposition stays DWM
    composited without tearing). Turn off to stay synced to monitor VSync.
*/
// ==/WindhawkModSettings==

#include <windhawk_api.h>

#include <d3d11.h>
#include <dxgi1_4.h>
#include <windows.h>

#include <algorithm>
#include <atomic>
#include <cfloat>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <mutex>
#include <unordered_map>
#include <vector>

namespace {

// ============================================================================
// Settings & Global Timing State
// ============================================================================

std::atomic<int> g_targetFps{120};
std::atomic<bool> g_smoothAnimation{true};
std::atomic<bool> g_highFpsWindowTracking{true};
std::atomic<bool> g_disableVsync{true};

int64_t g_qpcFreq = 10'000'000;
std::atomic<DWORD> g_uiThreadId{0};
std::atomic<uint64_t> g_synthRevision{1};
std::atomic<int64_t> g_lastPetPublishQpc{0};

inline int64_t NowQpc() {
    LARGE_INTEGER li{};
    QueryPerformanceCounter(&li);
    return li.QuadPart;
}

inline int64_t TargetPeriodQpc(int fps) {
    if (fps <= 0) {
        return 0;
    }
    return std::max<int64_t>(1, (g_qpcFreq + fps / 2) / fps);
}

// ============================================================================
// Desktop Migu Native Struct Layout (verified against x86-64 release binary)
// ============================================================================

struct Vec2 {
    float x;
    float y;
};

struct Vec3 {
    float x;
    float y;
    float z;
};

struct alignas(8) MiguDrawing {
    uint64_t spritesCap;       // 0x00
    void* spritesPtr;          // 0x08
    uint64_t spritesLen;       // 0x10
    uint64_t pointsCap;        // 0x18
    Vec3* pointsPtr;           // 0x20
    uint64_t pointsLen;        // 0x28
    uint64_t revision;         // 0x30
    Vec2 boundsLo;             // 0x38
    Vec2 boundsHi;             // 0x40
    Vec2 shift;                // 0x48
    Vec2 rotation;             // 0x50
    Vec2 pivot;                // 0x58
    Vec2 rotatedBoundsLo;      // 0x60
    Vec2 rotatedBoundsHi;      // 0x68
    uint8_t pad70[0x20];       // 0x70..0x8F
    float face[4];             // 0x90..0x9F
    float blink[2];            // 0xA0..0xA7
    uint8_t padA8[0x0C];       // 0xA8..0xB3
    float fringe;              // 0xB4
    float speech;              // 0xB8
    float phase;               // 0xBC
    uint8_t comics;            // 0xC0
    uint8_t padC1[0x07];       // 0xC1..0xC7
};

static_assert(sizeof(MiguDrawing) == 0xC8);
static_assert(offsetof(MiguDrawing, spritesPtr) == 0x08);
static_assert(offsetof(MiguDrawing, spritesLen) == 0x10);
static_assert(offsetof(MiguDrawing, pointsCap) == 0x18);
static_assert(offsetof(MiguDrawing, pointsPtr) == 0x20);
static_assert(offsetof(MiguDrawing, pointsLen) == 0x28);
static_assert(offsetof(MiguDrawing, revision) == 0x30);
static_assert(offsetof(MiguDrawing, boundsLo) == 0x38);
static_assert(offsetof(MiguDrawing, boundsHi) == 0x40);
static_assert(offsetof(MiguDrawing, shift) == 0x48);
static_assert(offsetof(MiguDrawing, rotation) == 0x50);
static_assert(offsetof(MiguDrawing, pivot) == 0x58);
static_assert(offsetof(MiguDrawing, rotatedBoundsLo) == 0x60);
static_assert(offsetof(MiguDrawing, rotatedBoundsHi) == 0x68);
static_assert(offsetof(MiguDrawing, face) == 0x90);
static_assert(offsetof(MiguDrawing, blink) == 0xA0);
static_assert(offsetof(MiguDrawing, fringe) == 0xB4);
static_assert(offsetof(MiguDrawing, speech) == 0xB8);
static_assert(offsetof(MiguDrawing, phase) == 0xBC);
static_assert(offsetof(MiguDrawing, comics) == 0xC0);

// ============================================================================
// Binary Patch Targets & Discovered Offsets
// ============================================================================

struct IntervalSlot {
    float* addr;
    float originalValue;
};

std::mutex g_patchMutex;
std::vector<IntervalSlot> g_intervalSlots;

// Desktop::scan() immediate nanosecond intervals inside .text
uint32_t* g_scanTrackNsAddr = nullptr;  // originally 50_000_000 ns (50 ms / 20 FPS)
uint32_t* g_scanIdleNsAddr = nullptr;   // originally 200_000_000 ns (200 ms / 5 FPS)
constexpr uint32_t kOrigScanTrackNs = 50'000'000u;
constexpr uint32_t kOrigScanIdleNs = 200'000'000u;

void* g_petPublishAddr = nullptr;
void* g_rendererPrintAddr = nullptr;
size_t g_offPetDrawing = 0;
size_t g_offPetLive = 0;
size_t g_offBrainTailGrip = 0;
size_t g_offBrainAct = 0;
bool g_hasBrainOffsets = false;

struct PeSection {
    const uint8_t* start = nullptr;
    size_t size = 0;
};

bool GetModuleSection(HMODULE mod, const char* secName, PeSection* out) {
    auto* base = reinterpret_cast<const uint8_t*>(mod);
    if (!base) {
        return false;
    }
    auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(base);
    if (dos->e_magic != IMAGE_DOS_SIGNATURE) {
        return false;
    }
    auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS64*>(base + dos->e_lfanew);
    if (nt->Signature != IMAGE_NT_SIGNATURE ||
        nt->OptionalHeader.Magic != IMAGE_NT_OPTIONAL_HDR64_MAGIC) {
        return false;
    }
    const IMAGE_SECTION_HEADER* sec = IMAGE_FIRST_SECTION(nt);
    for (WORD i = 0; i < nt->FileHeader.NumberOfSections; ++i) {
        if (std::strncmp(reinterpret_cast<const char*>(sec[i].Name), secName, 8) == 0) {
            out->start = base + sec[i].VirtualAddress;
            out->size = sec[i].Misc.VirtualSize;
            return true;
        }
    }
    return false;
}

bool InSection(const void* ptr, const PeSection& sec, size_t bytes) {
    auto p = reinterpret_cast<uintptr_t>(ptr);
    auto lo = reinterpret_cast<uintptr_t>(sec.start);
    auto hi = lo + sec.size;
    return p >= lo && p + bytes <= hi;
}

void AddIntervalSlot(float* addr, float orig) {
    for (const auto& s : g_intervalSlots) {
        if (s.addr == addr) {
            return;
        }
    }
    g_intervalSlots.push_back({addr, orig});
}

void FindBinaryTargets() {
    HMODULE exe = GetModuleHandleW(nullptr);
    PeSection text{}, rdata{};
    if (!GetModuleSection(exe, ".text", &text) ||
        !GetModuleSection(exe, ".rdata", &rdata)) {
        Wh_Log(L"Failed to locate .text/.rdata sections");
        return;
    }

    // ------------------------------------------------------------------------
    // 1. Stage::update wake interval float constants (1/60 and 1/120 in .rdata)
    // Register-agnostic scan around the 250 ms chasing threshold (0x0EE6B280):
    //   cmp <reg>, 0x0EE6B280
    //   setb <reg8>
    //   lea <reg64>, [rip + disp32]   -> [1/60, 1/120] in .rdata
    //   movss xmm0, [reg64 + reg*4]
    // Plus nearby movss xmm?, [rip + disp32] loading 1/60 in .rdata.
    // ------------------------------------------------------------------------
    constexpr uint8_t k250MsImm[] = {0x80, 0xB2, 0xE6, 0x0E};
    for (size_t i = 0; i + 20 <= text.size; ++i) {
        if (std::memcmp(text.start + i, k250MsImm, sizeof(k250MsImm)) != 0) {
            continue;
        }
        // Look within the next 16 bytes for lea reg64, [rip + disp32]
        // (REX 0x48 or 0x4C, opcode 0x8D, ModRM (b & 0xC7) == 0x05).
        bool matchedTable = false;
        for (size_t k = i + 4; k + 7 <= std::min(text.size, i + 20); ++k) {
            const uint8_t rex = text.start[k];
            const uint8_t op = text.start[k + 1];
            const uint8_t modrm = text.start[k + 2];
            if ((rex == 0x48 || rex == 0x4C) && op == 0x8D &&
                (modrm & 0xC7) == 0x05) {
                int32_t disp = 0;
                std::memcpy(&disp, text.start + k + 3, sizeof(disp));
                auto* table = reinterpret_cast<float*>(
                    const_cast<uint8_t*>(text.start + k + 7 + disp));
                if (InSection(table, rdata, sizeof(float) * 2) &&
                    std::fabs(table[0] - (1.0f / 60.0f)) < 1e-4f &&
                    std::fabs(table[1] - (1.0f / 120.0f)) < 1e-4f) {
                    AddIntervalSlot(&table[0], table[0]);
                    AddIntervalSlot(&table[1], table[1]);

                    // Scan nearby instructions for movss xmm?, [rip + disp32] loading 1/60.
                    size_t scanStart = (i > 160) ? (i - 160) : 0;
                    size_t scanEnd = std::min(text.size, i + 32);
                    for (size_t j = scanStart; j + 9 <= scanEnd; ++j) {
                        if (text.start[j] != 0xF3) {
                            continue;
                        }
                        size_t off = j + 1;
                        if ((text.start[off] & 0xF0) == 0x40) {
                            ++off;  // optional REX prefix
                        }
                        if (off + 7 <= scanEnd &&
                            text.start[off] == 0x0F && text.start[off + 1] == 0x10 &&
                            (text.start[off + 2] & 0xC7) == 0x05) {
                            int32_t d = 0;
                            std::memcpy(&d, text.start + off + 3, sizeof(d));
                            auto* p = reinterpret_cast<float*>(
                                const_cast<uint8_t*>(text.start + off + 7 + d));
                            if (InSection(p, rdata, sizeof(float)) &&
                                std::fabs(*p - (1.0f / 60.0f)) < 1e-4f) {
                                AddIntervalSlot(p, *p);
                            }
                        }
                    }
                    Wh_Log(L"Found %zu Stage::update wake interval slots",
                           g_intervalSlots.size());
                    matchedTable = true;
                    break;
                }
            }
        }
        if (matchedTable) {
            break;
        }
    }

    // ------------------------------------------------------------------------
    // 2. Renderer::print via unique uniform store of rig::FOLD (1.289f)
    // Pattern: C7 [40..47] 34 F4 FD A4 3F -> mov dword ptr [reg+34h], 0x3FA4FDF4
    // Resolve function start via RtlLookupFunctionEntry and verify Drawing.comics
    // at +0xC0 using a register-agnostic cmp byte ptr [reg+0xC0], 1 check.
    // ------------------------------------------------------------------------
    const uint8_t* foldHit = nullptr;
    size_t foldCount = 0;
    for (size_t i = 0; i + 7 <= text.size; ++i) {
        if (text.start[i] == 0xC7 &&
            (text.start[i + 1] & 0xF8) == 0x40 &&
            text.start[i + 2] == 0x34 &&
            text.start[i + 3] == 0xF4 && text.start[i + 4] == 0xFD &&
            text.start[i + 5] == 0xA4 && text.start[i + 6] == 0x3F) {
            foldHit = text.start + i;
            ++foldCount;
        }
    }
    if (foldCount == 1 && foldHit) {
        DWORD64 imgBase = 0;
        PRUNTIME_FUNCTION rf = RtlLookupFunctionEntry(
            reinterpret_cast<DWORD64>(foldHit), &imgBase, nullptr);
        if (rf) {
            const uint8_t* fnStart =
                reinterpret_cast<const uint8_t*>(imgBase + rf->BeginAddress);
            const uint8_t* fnEnd =
                reinterpret_cast<const uint8_t*>(imgBase + rf->EndAddress);
            // Verify Drawing.comics check: cmp byte ptr [any_reg+0xC0], 1
            // Encoding: [REX?] 80 <ModRM: mod=10, reg=7, rm> [SIB if rm==4] C0 00 00 00 01
            bool layoutVerified = false;
            for (const uint8_t* p = fnStart; p + 8 <= fnEnd; ++p) {
                if (p[0] != 0x80 || (p[1] & 0xF8) != 0xB8) {
                    continue;
                }
                const uint8_t rm = p[1] & 0x07;
                const uint8_t* dispPtr = (rm == 4) ? (p + 3) : (p + 2);
                if (dispPtr + 5 <= fnEnd &&
                    dispPtr[0] == 0xC0 && dispPtr[1] == 0x00 &&
                    dispPtr[2] == 0x00 && dispPtr[3] == 0x00 &&
                    dispPtr[4] == 0x01) {
                    layoutVerified = true;
                    break;
                }
            }
            if (layoutVerified) {
                g_rendererPrintAddr = const_cast<uint8_t*>(fnStart);
                Wh_Log(L"Found Renderer::print at %p", g_rendererPrintAddr);
            } else {
                Wh_Log(L"Renderer::print found but Drawing layout mismatch; skipping interpolation");
            }
        }
    }

    // ------------------------------------------------------------------------
    // 3. Pet::publish prologue + dynamic extraction of Pet.drawing / Pet.live offsets
    // Primary match:
    //   41 56 56 57 53 48 83 EC ?? 48 89 CE  (prologue + mov rsi, rcx)
    //   48 8D B9 <drawing_points_cap_off>    (lea rdi, [rcx + off])
    //   48 8B 91 <live_points_ptr_off>       (mov rdx, [rcx + off])
    //   48 8B 99 <live_points_len_off>       (mov rbx, [rcx + off])
    // ------------------------------------------------------------------------
    const uint8_t* pubHit = nullptr;
    size_t pubCount = 0;
    for (size_t i = 0; i + 33 <= text.size; ++i) {
        const uint8_t* p = text.start + i;
        if (p[0] == 0x41 && p[1] == 0x56 && p[2] == 0x56 && p[3] == 0x57 &&
            p[4] == 0x53 && p[5] == 0x48 && p[6] == 0x83 && p[7] == 0xEC &&
            p[9] == 0x48 && p[10] == 0x89 && p[11] == 0xCE &&
            p[12] == 0x48 && p[13] == 0x8D && p[14] == 0xB9 &&
            p[19] == 0x48 && p[20] == 0x8B && p[21] == 0x91 &&
            p[26] == 0x48 && p[27] == 0x8B && p[28] == 0x99) {
            pubHit = p;
            ++pubCount;
        }
    }
    if (pubCount == 1 && pubHit) {
        uint32_t offDrawPtsCap = 0;
        uint32_t offLivePtsPtr = 0;
        uint32_t offLivePtsLen = 0;
        std::memcpy(&offDrawPtsCap, pubHit + 15, sizeof(offDrawPtsCap));
        std::memcpy(&offLivePtsPtr, pubHit + 22, sizeof(offLivePtsPtr));
        std::memcpy(&offLivePtsLen, pubHit + 29, sizeof(offLivePtsLen));
        if (offDrawPtsCap >= offsetof(MiguDrawing, pointsCap) &&
            offLivePtsPtr >= offsetof(MiguDrawing, pointsPtr) &&
            offLivePtsLen == offLivePtsPtr + 8) {
            size_t offDrawing = offDrawPtsCap - offsetof(MiguDrawing, pointsCap);
            size_t offLive = offLivePtsPtr - offsetof(MiguDrawing, pointsPtr);
            if (offLive > offDrawing && (offLive - offDrawing) == sizeof(MiguDrawing)) {
                g_petPublishAddr = const_cast<uint8_t*>(pubHit);
                g_offPetDrawing = offDrawing;
                g_offPetLive = offLive;
                Wh_Log(L"Found Pet::publish at %p (drawing=+0x%zx, live=+0x%zx)",
                       g_petPublishAddr, g_offPetDrawing, g_offPetLive);
            }
        }
    }

    // ------------------------------------------------------------------------
    // 4. Register-agnostic extraction of Brain.tail_grip and Brain.act offsets
    // from Pet::active_physics() bitmask (0x06C40000):
    //   cmp qword ptr [base + offTail], 0
    //   jne ...
    //   movzx reg32, byte ptr [base + offAct]
    //   cmp reg32, 0x1A (26)
    //   ja  ...
    //   mov maskReg, 0x06C40000
    //   bt  maskReg, reg32
    // ------------------------------------------------------------------------
    for (size_t i = 32; i + 8 <= text.size && g_offPetDrawing > 0; ++i) {
        const uint8_t* p = text.start + i;
        // Match mov r32, 0x06C40000 (opcode B8..BF) followed by bt (0F A3)
        if (p[0] < 0xB8 || p[0] > 0xBF ||
            p[1] != 0x00 || p[2] != 0x00 || p[3] != 0xC4 || p[4] != 0x06 ||
            p[5] != 0x0F || p[6] != 0xA3) {
            continue;
        }
        // Scan backwards up to 40 bytes for:
        //   cmp reg32, 0x1A (83 F8..FF 1A)
        // preceded by movzx r32, byte ptr [base + disp32] (0F B6 <mod=10> [SIB] <disp32>)
        // preceded by jne + cmp qword ptr [base + disp32], 0 ((48|49) 83 <mod=10,reg=7> [SIB] <disp32> 00).
        const uint8_t* cmp1A = nullptr;
        for (size_t back = 2; back <= 12; ++back) {
            const uint8_t* c = p - back;
            if (c[0] == 0x83 && (c[1] & 0xF8) == 0xF8 && c[2] == 0x1A) {
                cmp1A = c;
                break;
            }
        }
        if (!cmp1A) {
            continue;
        }

        // Find movzx r32, byte ptr [base + disp32] ending right at cmp1A
        // (7 bytes without SIB: 0F B6 modrm disp32; 8 bytes with SIB: 0F B6 modrm sib disp32;
        // plus optional 1-byte REX prefix immediately before 0F B6).
        bool foundAct = false;
        uint32_t offAct = 0;
        const uint8_t* movzxStart = nullptr;
        for (size_t len : {size_t(7), size_t(8)}) {
            const uint8_t* m = cmp1A - len;
            if (m[0] == 0x0F && m[1] == 0xB6 && (m[2] & 0xC0) == 0x80) {
                const bool hasSib = (m[2] & 0x07) == 4;
                if ((hasSib && len == 8) || (!hasSib && len == 7)) {
                    std::memcpy(&offAct, hasSib ? (m + 4) : (m + 3), sizeof(offAct));
                    movzxStart = m;
                    if (movzxStart > text.start && (movzxStart[-1] & 0xF0) == 0x40) {
                        --movzxStart;  // include REX prefix
                    }
                    foundAct = true;
                    break;
                }
            }
        }
        if (!foundAct || offAct >= g_offPetDrawing) {
            continue;
        }

        // Find cmp qword ptr [base + disp32], 0 just before the jne preceding movzxStart.
        for (size_t back = 8; back <= 18; ++back) {
            const uint8_t* t = movzxStart - back;
            if ((t[0] == 0x48 || t[0] == 0x49) && t[1] == 0x83 &&
                (t[2] & 0xF8) == 0xB8) {
                const bool hasSib = (t[2] & 0x07) == 4;
                const uint8_t* dispPtr = hasSib ? (t + 4) : (t + 3);
                const uint8_t* immPtr = dispPtr + 4;
                const uint8_t* afterCmp = immPtr + 1;
                if (*immPtr == 0x00 &&
                    ((afterCmp[0] == 0x75 && afterCmp + 2 == movzxStart) ||
                     (afterCmp[0] == 0x0F && afterCmp[1] == 0x85 && afterCmp + 6 == movzxStart))) {
                    uint32_t offTail = 0;
                    std::memcpy(&offTail, dispPtr, sizeof(offTail));
                    if (offTail < offAct && (offAct - offTail) < 0x400) {
                        g_offBrainTailGrip = offTail;
                        g_offBrainAct = offAct;
                        g_hasBrainOffsets = true;
                        Wh_Log(L"Found Brain offsets (tail_grip=+0x%zx, act=+0x%zx)",
                               g_offBrainTailGrip, g_offBrainAct);
                        break;
                    }
                }
            }
        }
        if (g_hasBrainOffsets) {
            break;
        }
    }

    // ------------------------------------------------------------------------
    // 5. Desktop::scan() window-tracking interval immediates in .text
    // Register-agnostic match for the three nanosecond immediates within one block:
    //   mov r32, 50_000_000  (0x02FAF080 — tracking == true)
    //   mov r32, 200_000_000 (0x0BEBC200 — desktop floor / idle)
    //   mov r32, 300_000_000 (0x11E1A300 — fullscreen)
    // ------------------------------------------------------------------------
    constexpr uint8_t k50Ms[] = {0x80, 0xF0, 0xFA, 0x02};
    constexpr uint8_t k200Ms[] = {0x00, 0xC2, 0xEB, 0x0B};
    constexpr uint8_t k300Ms[] = {0x00, 0xA3, 0xE1, 0x11};
    for (size_t i = 1; i + 4 <= text.size; ++i) {
        if (std::memcmp(text.start + i, k50Ms, sizeof(k50Ms)) != 0 ||
            text.start[i - 1] < 0xB8 || text.start[i - 1] > 0xBF) {
            continue;
        }
        const size_t winStart = (i > 24) ? (i - 24) : 1;
        const size_t winEnd = std::min(text.size - 4, i + 32);
        uint32_t* idleAddr = nullptr;
        bool has300Ms = false;
        for (size_t j = winStart; j <= winEnd; ++j) {
            if (text.start[j - 1] < 0xB8 || text.start[j - 1] > 0xBF) {
                continue;
            }
            if (!idleAddr && std::memcmp(text.start + j, k200Ms, sizeof(k200Ms)) == 0) {
                idleAddr = reinterpret_cast<uint32_t*>(const_cast<uint8_t*>(text.start + j));
            }
            if (std::memcmp(text.start + j, k300Ms, sizeof(k300Ms)) == 0) {
                has300Ms = true;
            }
        }
        if (idleAddr && has300Ms) {
            g_scanTrackNsAddr = reinterpret_cast<uint32_t*>(
                const_cast<uint8_t*>(text.start + i));
            g_scanIdleNsAddr = idleAddr;
            Wh_Log(L"Found Desktop::scan intervals (track=%p, idle=%p)",
                   g_scanTrackNsAddr, g_scanIdleNsAddr);
            break;
        }
    }
}

void PatchCodeU32(uint32_t* addr, uint32_t value) {
    if (!addr || *addr == value) {
        return;
    }
    DWORD oldProt = 0;
    if (VirtualProtect(addr, sizeof(uint32_t), PAGE_EXECUTE_READWRITE, &oldProt)) {
        *addr = value;
        FlushInstructionCache(GetCurrentProcess(), addr, sizeof(uint32_t));
        DWORD dummy = 0;
        VirtualProtect(addr, sizeof(uint32_t), oldProt, &dummy);
    }
}

void ApplyWindowScanPatch(int targetFps, bool enabled) {
    std::lock_guard<std::mutex> lock(g_patchMutex);
    if (!g_scanTrackNsAddr || !g_scanIdleNsAddr) {
        return;
    }

    uint32_t trackNs = kOrigScanTrackNs;
    uint32_t idleNs = kOrigScanIdleNs;
    if (enabled && targetFps > 20) {
        // Use 75% of one frame period (clamped to [1 ms, 50 ms]) so minor
        // timer wakeup jitter never causes Desktop::scan() to skip a frame,
        // while avoiding duplicate EnumWindows calls on mid-frame substeps.
        uint64_t periodNs = 1'000'000'000ull / static_cast<uint64_t>(targetFps);
        uint64_t desiredTrack = (periodNs * 3ull) / 4ull;
        desiredTrack = std::clamp<uint64_t>(desiredTrack, 1'000'000ull, kOrigScanTrackNs);
        trackNs = static_cast<uint32_t>(desiredTrack);
        // Also make desktop-floor ledge/wall discovery 4x more responsive
        // (50 ms / 20 Hz instead of 200 ms / 5 Hz) at minimal CPU cost.
        idleNs = kOrigScanTrackNs;
    }

    PatchCodeU32(g_scanTrackNsAddr, trackNs);
    PatchCodeU32(g_scanIdleNsAddr, idleNs);
}

void ApplyIntervalPatch(int targetFps) {
    std::lock_guard<std::mutex> lock(g_patchMutex);
    for (const auto& slot : g_intervalSlots) {
        float desired = slot.originalValue;
        if (targetFps > 0) {
            float targetInterval = 1.0f / static_cast<float>(targetFps);
            // Keep wake interval at least as frequent as stock (60/120 Hz)
            // so input polling and 20 Hz simulation ticks never lag, while
            // speeding it up to match high target FPS values (> 60 / > 120).
            desired = std::min(slot.originalValue, targetInterval);
        }
        DWORD oldProt = 0;
        if (VirtualProtect(slot.addr, sizeof(float), PAGE_READWRITE, &oldProt)) {
            *slot.addr = desired;
            DWORD dummy = 0;
            VirtualProtect(slot.addr, sizeof(float), oldProt, &dummy);
        }
    }
}

// ============================================================================
// Per-Window Frame Pacer (RedrawWindow + SetWaitableTimer hooks)
// ============================================================================

struct WindowPacerState {
    HWND hwnd = nullptr;
    int64_t nextDrawQpc = 0;
    int64_t lastNativeRedrawQpc = 0;
    bool pendingRedraw = false;
};

std::mutex g_windowMutex;
std::vector<WindowPacerState> g_windows;

WindowPacerState* FindOrAddWindowLocked(HWND hwnd) {
    for (auto& w : g_windows) {
        if (w.hwnd == hwnd) {
            return &w;
        }
    }
    g_windows.push_back(WindowPacerState{hwnd, 0, 0, false});
    return &g_windows.back();
}

void ResetAllWindowPacers() {
    std::lock_guard<std::mutex> lock(g_windowMutex);
    for (auto& w : g_windows) {
        w.nextDrawQpc = 0;
    }
}

using RedrawWindow_t = decltype(&RedrawWindow);
RedrawWindow_t RedrawWindow_orig = nullptr;

BOOL WINAPI RedrawWindow_hook(HWND hWnd,
                              const RECT* lprcUpdate,
                              HRGN hrgnUpdate,
                              UINT flags) {
    // winit::Window::request_redraw() always calls
    // RedrawWindow(hwnd, NULL, NULL, RDW_INTERNALPAINT).
    const bool isWinitRedraw =
        hWnd != nullptr && lprcUpdate == nullptr && hrgnUpdate == nullptr &&
        flags == RDW_INTERNALPAINT &&
        GetWindowLongPtrW(hWnd, GWLP_USERDATA) != 0;

    if (!isWinitRedraw) {
        return RedrawWindow_orig(hWnd, lprcUpdate, hrgnUpdate, flags);
    }

    DWORD tid = GetWindowThreadProcessId(hWnd, nullptr);
    if (tid != 0 && tid == GetCurrentThreadId()) {
        g_uiThreadId.store(tid, std::memory_order_relaxed);
    }

    const int fps = g_targetFps.load(std::memory_order_relaxed);
    const int64_t now = NowQpc();

    {
        std::lock_guard<std::mutex> lock(g_windowMutex);
        WindowPacerState* w = FindOrAddWindowLocked(hWnd);
        w->lastNativeRedrawQpc = now;

        if (fps <= 0) {
            w->nextDrawQpc = 0;
            w->pendingRedraw = false;
            // Fall through to original below.
        } else {
            const int64_t period = TargetPeriodQpc(fps);
            if (w->nextDrawQpc == 0 || now >= w->nextDrawQpc) {
                if (w->nextDrawQpc == 0 || (now - w->nextDrawQpc) > period) {
                    w->nextDrawQpc = now + period;
                } else {
                    w->nextDrawQpc += period;
                }
                w->pendingRedraw = false;
            } else {
                // Defer until nextDrawQpc so actual FPS stays steady at TargetFps
                // (prevents off-cadence double draws and enables FPS < 20).
                w->pendingRedraw = true;
                return TRUE;
            }
        }
    }

    return RedrawWindow_orig(hWnd, lprcUpdate, hrgnUpdate, flags);
}

using SetWaitableTimer_t = decltype(&SetWaitableTimer);
SetWaitableTimer_t SetWaitableTimer_orig = nullptr;

BOOL WINAPI SetWaitableTimer_hook(HANDLE hTimer,
                                  const LARGE_INTEGER* lpDueTime,
                                  LONG lPeriod,
                                  PTIMERAPCROUTINE pfnCompletionRoutine,
                                  LPVOID lpArgToCompletionRoutine,
                                  BOOL fResume) {
    const int fps = g_targetFps.load(std::memory_order_relaxed);
    const DWORD uiTid = g_uiThreadId.load(std::memory_order_relaxed);

    if (fps <= 0 || uiTid == 0 || GetCurrentThreadId() != uiTid ||
        !lpDueTime || lpDueTime->QuadPart >= 0) {
        return SetWaitableTimer_orig(hTimer, lpDueTime, lPeriod,
                                     pfnCompletionRoutine,
                                     lpArgToCompletionRoutine, fResume);
    }

    const int64_t now = NowQpc();
    const int64_t period = TargetPeriodQpc(fps);
    // Active Desktop Migu stages natively request a redraw at least every 50 ms
    // (20 Hz). If no native redraw arrived for > 250 ms, Migu is fullscreen-hidden
    // or occluded, so avoid injecting extra draws to keep idle GPU usage at 0%.
    const int64_t activeWindowLimit = g_qpcFreq / 4;  // 250 ms

    std::vector<HWND> toRedraw;
    int64_t minRemainingQpc = INT64_MAX;

    {
        std::lock_guard<std::mutex> lock(g_windowMutex);
        for (size_t i = 0; i < g_windows.size();) {
            auto& w = g_windows[i];
            if (!IsWindow(w.hwnd)) {
                g_windows.erase(g_windows.begin() + i);
                continue;
            }
            ++i;

            const bool visible = IsWindowVisible(w.hwnd) && !IsIconic(w.hwnd);
            const int64_t lastPub = g_lastPetPublishQpc.load(std::memory_order_relaxed);
            // In v0.3.0+, multi-Migu Windows sessions use draw_inline and skip
            // RedrawWindow on regular ticks, so also treat recent Pet::publish
            // activity as active when multiple Migu windows exist.
            const bool recentlyActive =
                (w.lastNativeRedrawQpc != 0 &&
                 (now - w.lastNativeRedrawQpc) <= activeWindowLimit) ||
                (g_windows.size() > 1 && lastPub != 0 &&
                 (now - lastPub) <= activeWindowLimit);

            // Inject intermediate frames only when TargetFps > 20 and Migu is
            // actively animating, OR flush a deferred native redraw (e.g.
            // resize / fullscreen-clear / FPS < 20 throttling).
            const bool wantDrive =
                w.pendingRedraw || (fps > 20 && visible && recentlyActive);
            if (!wantDrive) {
                continue;
            }

            if (w.nextDrawQpc == 0 || now >= w.nextDrawQpc) {
                if (w.nextDrawQpc == 0 || (now - w.nextDrawQpc) > period) {
                    w.nextDrawQpc = now + period;
                } else {
                    w.nextDrawQpc += period;
                }
                w.pendingRedraw = false;
                toRedraw.push_back(w.hwnd);
            }

            int64_t rem = w.nextDrawQpc - now;
            if (rem > 0 && rem < minRemainingQpc) {
                minRemainingQpc = rem;
            }
        }
    }

    // Trigger WM_PAINT outside lock. RDW_INTERNALPAINT does not invoke WndProc
    // synchronously; MsgWaitForMultipleObjectsEx wakes immediately on QS_PAINT.
    for (HWND hwnd : toRedraw) {
        RedrawWindow_orig(hwnd, nullptr, nullptr, RDW_INTERNALPAINT);
    }

    // Clamp relative timer so windowed mode (20 Hz native wake) and deferred
    // redraws wake right on time for nextDrawQpc.
    LARGE_INTEGER adjustedDue = *lpDueTime;
    if (minRemainingQpc < INT64_MAX) {
        // Convert QPC ticks to Windows 100ns relative timer units (negative).
        double remSec = static_cast<double>(minRemainingQpc) /
                        static_cast<double>(g_qpcFreq);
        int64_t rem100ns = std::max<int64_t>(1000, static_cast<int64_t>(remSec * 10'000'000.0));
        int64_t desiredDue = -rem100ns;
        // Larger (less negative) means sooner wakeup.
        if (desiredDue > adjustedDue.QuadPart) {
            adjustedDue.QuadPart = desiredDue;
        }
    }

    return SetWaitableTimer_orig(hTimer, &adjustedDue, lPeriod,
                                 pfnCompletionRoutine,
                                 lpArgToCompletionRoutine, fResume);
}

// ============================================================================
// Smooth Pose Interpolation & Live 120 Hz Physics Mesh (Pet::publish + Renderer::print)
// ============================================================================

struct PetInterpState {
    std::vector<Vec3> prevPoints;
    std::vector<Vec3> currPoints;
    Vec2 prevBoundsLo{};
    Vec2 prevBoundsHi{};
    Vec2 currBoundsLo{};
    Vec2 currBoundsHi{};
    float prevBlink[2]{};
    float currBlink[2]{};
    float prevFringe = 0.0f;
    float currFringe = 0.0f;
    float prevSpeech = 0.0f;
    float currSpeech = 0.0f;
    uint64_t currRevision = 0;
    int64_t lastPublishQpc = 0;
    int64_t lastSeenQpc = 0;
    bool hasPrev = false;

    // Last rendered live mesh so transitioning from Hold/Drop -> Land has no pop.
    bool usedLiveRecently = false;
    std::vector<Vec3> lastLivePoints;
    Vec2 lastLiveBoundsLo{};
    Vec2 lastLiveBoundsHi{};
    float lastLiveBlink[2]{};
    float lastLiveFringe = 0.0f;
    float lastLiveSpeech = 0.0f;
};

std::mutex g_interpMutex;
std::unordered_map<const MiguDrawing*, PetInterpState> g_petStates;

void BakeDrawingPoints(const MiguDrawing* d,
                       std::vector<Vec3>& outPts,
                       Vec2& outLo,
                       Vec2& outHi) {
    const size_t n = static_cast<size_t>(d->pointsLen);
    outPts.resize(n);
    const bool identityRot =
        std::fabs(d->rotation.x - 1.0f) < 1e-6f && std::fabs(d->rotation.y) < 1e-6f;
    const bool zeroShift =
        std::fabs(d->shift.x) < 1e-6f && std::fabs(d->shift.y) < 1e-6f;

    if (identityRot && zeroShift) {
        std::memcpy(outPts.data(), d->pointsPtr, n * sizeof(Vec3));
        outLo = d->boundsLo;
        outHi = d->boundsHi;
        return;
    }

    float loX = FLT_MAX, loY = FLT_MAX;
    float hiX = -FLT_MAX, hiY = -FLT_MAX;
    const float rx = d->rotation.x;
    const float ry = d->rotation.y;
    const float px = d->pivot.x;
    const float py = d->pivot.y;
    const float sx = d->shift.x;
    const float sy = d->shift.y;

    for (size_t i = 0; i < n; ++i) {
        const Vec3& src = d->pointsPtr[i];
        float x, y;
        if (identityRot) {
            x = src.x + sx;
            y = src.y + sy;
        } else {
            float dx = src.x - px;
            float dy = src.y - py;
            x = px + (rx * dx - ry * dy) + sx;
            y = py + (ry * dx + rx * dy) + sy;
        }
        outPts[i] = {x, y, src.z};
        if (x < loX) loX = x;
        if (y < loY) loY = y;
        if (x > hiX) hiX = x;
        if (y > hiY) hiY = y;
    }
    outLo = {loX, loY};
    outHi = {hiX, hiY};
}

using PetPublish_t = void (*)(void* pet);
PetPublish_t PetPublish_orig = nullptr;

void PetPublish_hook(void* pet) {
    const auto* drawing = reinterpret_cast<const MiguDrawing*>(
        reinterpret_cast<const uint8_t*>(pet) + g_offPetDrawing);

    {
        std::lock_guard<std::mutex> lock(g_interpMutex);
        PetInterpState& st = g_petStates[drawing];

        if (st.usedLiveRecently && !st.lastLivePoints.empty() &&
            st.lastLivePoints.size() == static_cast<size_t>(drawing->pointsLen)) {
            st.prevPoints = st.lastLivePoints;
            st.prevBoundsLo = st.lastLiveBoundsLo;
            st.prevBoundsHi = st.lastLiveBoundsHi;
            st.prevBlink[0] = st.lastLiveBlink[0];
            st.prevBlink[1] = st.lastLiveBlink[1];
            st.prevFringe = st.lastLiveFringe;
            st.prevSpeech = st.lastLiveSpeech;
            st.hasPrev = true;
        } else if (drawing->pointsPtr && drawing->pointsLen > 0 &&
                   drawing->pointsLen < 200'000) {
            BakeDrawingPoints(drawing, st.prevPoints, st.prevBoundsLo, st.prevBoundsHi);
            st.prevBlink[0] = drawing->blink[0];
            st.prevBlink[1] = drawing->blink[1];
            st.prevFringe = drawing->fringe;
            st.prevSpeech = drawing->speech;
            st.hasPrev = true;
        } else {
            st.hasPrev = false;
        }
        st.usedLiveRecently = false;
    }

    PetPublish_orig(pet);

    const int64_t now = NowQpc();
    g_lastPetPublishQpc.store(now, std::memory_order_relaxed);
    {
        std::lock_guard<std::mutex> lock(g_interpMutex);
        PetInterpState& st = g_petStates[drawing];
        if (drawing->pointsPtr && drawing->pointsLen > 0 &&
            drawing->pointsLen < 200'000) {
            const size_t n = static_cast<size_t>(drawing->pointsLen);
            st.currPoints.resize(n);
            std::memcpy(st.currPoints.data(), drawing->pointsPtr, n * sizeof(Vec3));
            st.currBoundsLo = drawing->boundsLo;
            st.currBoundsHi = drawing->boundsHi;
            st.currBlink[0] = drawing->blink[0];
            st.currBlink[1] = drawing->blink[1];
            st.currFringe = drawing->fringe;
            st.currSpeech = drawing->speech;
            st.currRevision = drawing->revision;
            st.lastPublishQpc = now;
            st.lastSeenQpc = now;
            if (st.prevPoints.size() != n) {
                st.hasPrev = false;
            }
        } else {
            st.hasPrev = false;
            st.currPoints.clear();
        }

        // Prune stale entries (e.g. removed pets or Vec<Stage> reallocations).
        const int64_t staleThreshold = g_qpcFreq * 10;
        for (auto it = g_petStates.begin(); it != g_petStates.end();) {
            if (it->first != drawing &&
                (now - it->second.lastSeenQpc) > staleThreshold) {
                it = g_petStates.erase(it);
            } else {
                ++it;
            }
        }
    }
}

using RendererPrint_t = void (*)(void* renderer,
                                 void* encoder,
                                 void* output,
                                 const void* view,
                                 const MiguDrawing* drawing,
                                 const void* backing);
RendererPrint_t RendererPrint_orig = nullptr;

void RendererPrint_hook(void* renderer,
                        void* encoder,
                        void* output,
                        const void* view,
                        const MiguDrawing* drawing,
                        const void* backing) {
    const int fps = g_targetFps.load(std::memory_order_relaxed);
    if (fps <= 20 || !g_smoothAnimation.load(std::memory_order_relaxed) || !drawing) {
        RendererPrint_orig(renderer, encoder, output, view, drawing, backing);
        return;
    }

    thread_local std::vector<Vec3> tlsInterpPoints;
    MiguDrawing tempDrawing{};
    bool useTemp = false;

    {
        std::lock_guard<std::mutex> lock(g_interpMutex);
        auto it = g_petStates.find(drawing);
        if (it != g_petStates.end()) {
            PetInterpState& st = it->second;
            const int64_t now = NowQpc();
            st.lastSeenQpc = now;

            if (drawing->revision != st.currRevision) {
                // Drawing was relocated/reframed outside Pet::publish — render
                // directly without interpolating across the discontinuity.
                st.hasPrev = false;
                st.usedLiveRecently = false;
            } else {
                // Check if Migu is in a direct high-rate interaction where
                // Pet.live is simulated at 120 Hz + updated on every input.
                bool directLive = false;
                const uint8_t* petBase =
                    reinterpret_cast<const uint8_t*>(drawing) - g_offPetDrawing;
                if (g_hasBrainOffsets) {
                    uint64_t tailGrip = 0;
                    uint8_t act = 0;
                    std::memcpy(&tailGrip, petBase + g_offBrainTailGrip, sizeof(tailGrip));
                    std::memcpy(&act, petBase + g_offBrainAct, sizeof(act));
                    // Action bitmask: Hang(18), Press(22), Brush(23), Hold(25), Drop(26)
                    directLive = (tailGrip != 0) ||
                                 (act <= 26 && ((0x06C40000u >> act) & 1u) != 0);
                }

                if (directLive) {
                    const auto* live = reinterpret_cast<const MiguDrawing*>(
                        petBase + g_offPetLive);
                    if (live->pointsPtr && live->pointsLen == drawing->pointsLen &&
                        live->pointsLen > 0 && live->pointsLen < 200'000) {
                        tempDrawing = *live;
                        // Keep sprites and comics flag from published Drawing.
                        tempDrawing.spritesCap = drawing->spritesCap;
                        tempDrawing.spritesPtr = drawing->spritesPtr;
                        tempDrawing.spritesLen = drawing->spritesLen;
                        tempDrawing.comics = drawing->comics;

                        BakeDrawingPoints(live, st.lastLivePoints,
                                          st.lastLiveBoundsLo, st.lastLiveBoundsHi);
                        st.lastLiveBlink[0] = live->blink[0];
                        st.lastLiveBlink[1] = live->blink[1];
                        st.lastLiveFringe = live->fringe;
                        st.lastLiveSpeech = live->speech;
                        st.usedLiveRecently = true;
                        useTemp = true;
                    }
                } else if (st.hasPrev && !st.currPoints.empty() &&
                           st.prevPoints.size() == st.currPoints.size()) {
                    const double elapsed =
                        static_cast<double>(now - st.lastPublishQpc) /
                        static_cast<double>(g_qpcFreq);
                    float alpha = static_cast<float>(elapsed / 0.05);  // DT = 1/20 s
                    if (alpha < 0.0f) alpha = 0.0f;

                    if (alpha < 0.999f) {
                        // Guard against teleports (monitor crossing / resize).
                        const float prevCx = 0.5f * (st.prevBoundsLo.x + st.prevBoundsHi.x);
                        const float prevCy = 0.5f * (st.prevBoundsLo.y + st.prevBoundsHi.y);
                        const float currCx = 0.5f * (st.currBoundsLo.x + st.currBoundsHi.x);
                        const float currCy = 0.5f * (st.currBoundsLo.y + st.currBoundsHi.y);
                        const float jumpDx = currCx - prevCx;
                        const float jumpDy = currCy - prevCy;

                        if (jumpDx * jumpDx + jumpDy * jumpDy <= 4.0f) {
                            const size_t n = st.currPoints.size();
                            tlsInterpPoints.resize(n);
                            const Vec3* prev = st.prevPoints.data();
                            const Vec3* curr = st.currPoints.data();
                            Vec3* dst = tlsInterpPoints.data();

                            float loX = FLT_MAX, loY = FLT_MAX;
                            float hiX = -FLT_MAX, hiY = -FLT_MAX;
                            float maxDeltaSq = 0.0f;

                            for (size_t i = 0; i < n; ++i) {
                                const float dx = curr[i].x - prev[i].x;
                                const float dy = curr[i].y - prev[i].y;
                                const float dz = curr[i].z - prev[i].z;
                                const float dsq = dx * dx + dy * dy + dz * dz;
                                if (dsq > maxDeltaSq) maxDeltaSq = dsq;

                                const float x = prev[i].x + dx * alpha;
                                const float y = prev[i].y + dy * alpha;
                                const float z = prev[i].z + dz * alpha;
                                dst[i] = {x, y, z};
                                if (x < loX) loX = x;
                                if (y < loY) loY = y;
                                if (x > hiX) hiX = x;
                                if (y > hiY) hiY = y;
                            }

                            const bool scalarChanged =
                                std::fabs(st.currBlink[0] - st.prevBlink[0]) > 1e-4f ||
                                std::fabs(st.currBlink[1] - st.prevBlink[1]) > 1e-4f ||
                                std::fabs(st.currFringe - st.prevFringe) > 1e-4f ||
                                std::fabs(st.currSpeech - st.prevSpeech) > 1e-4f;

                            if (maxDeltaSq > 1e-10f || scalarChanged) {
                                tempDrawing = *drawing;
                                tempDrawing.pointsPtr = tlsInterpPoints.data();
                                tempDrawing.pointsLen = n;
                                tempDrawing.pointsCap = tlsInterpPoints.capacity();
                                tempDrawing.boundsLo = {loX, loY};
                                tempDrawing.boundsHi = {hiX, hiY};

                                const bool identityRot =
                                    std::fabs(tempDrawing.rotation.x - 1.0f) < 1e-5f &&
                                    std::fabs(tempDrawing.rotation.y) < 1e-5f;
                                if (identityRot) {
                                    tempDrawing.rotatedBoundsLo = {loX, loY};
                                    tempDrawing.rotatedBoundsHi = {hiX, hiY};
                                } else {
                                    tempDrawing.rotatedBoundsLo = {
                                        std::min(loX, drawing->rotatedBoundsLo.x),
                                        std::min(loY, drawing->rotatedBoundsLo.y),
                                    };
                                    tempDrawing.rotatedBoundsHi = {
                                        std::max(hiX, drawing->rotatedBoundsHi.x),
                                        std::max(hiY, drawing->rotatedBoundsHi.y),
                                    };
                                }

                                tempDrawing.blink[0] =
                                    st.prevBlink[0] + (st.currBlink[0] - st.prevBlink[0]) * alpha;
                                tempDrawing.blink[1] =
                                    st.prevBlink[1] + (st.currBlink[1] - st.prevBlink[1]) * alpha;
                                tempDrawing.fringe =
                                    st.prevFringe + (st.currFringe - st.prevFringe) * alpha;
                                tempDrawing.speech =
                                    st.prevSpeech + (st.currSpeech - st.prevSpeech) * alpha;
                                tempDrawing.revision =
                                    0x8000000000000000ULL |
                                    g_synthRevision.fetch_add(1, std::memory_order_relaxed);
                                useTemp = true;
                            }
                        }
                    }
                }
            }
        }
    }

    RendererPrint_orig(renderer, encoder, output, view,
                       useTemp ? &tempDrawing : drawing, backing);
}

// ============================================================================
// DXGI SwapChain VSync Override (IDXGISwapChain::Present / Present1)
// ============================================================================

using DXGISwapChain_Present_t = HRESULT(STDMETHODCALLTYPE*)(
    IDXGISwapChain* pThis, UINT SyncInterval, UINT Flags);
DXGISwapChain_Present_t DXGISwapChain_Present_orig = nullptr;

HRESULT STDMETHODCALLTYPE DXGISwapChain_Present_hook(IDXGISwapChain* pThis,
                                                     UINT SyncInterval,
                                                     UINT Flags) {
    UINT origSync = SyncInterval;
    if (g_targetFps.load(std::memory_order_relaxed) > 0 &&
        g_disableVsync.load(std::memory_order_relaxed) &&
        !(Flags & DXGI_PRESENT_TEST)) {
        SyncInterval = 0;
    }

    HRESULT hr = DXGISwapChain_Present_orig(pThis, SyncInterval, Flags);
    if (hr == DXGI_ERROR_INVALID_CALL && SyncInterval != origSync) {
        hr = DXGISwapChain_Present_orig(pThis, origSync, Flags);
    }
    return hr;
}

using DXGISwapChain1_Present1_t = HRESULT(STDMETHODCALLTYPE*)(
    IDXGISwapChain1* pThis,
    UINT SyncInterval,
    UINT PresentFlags,
    const DXGI_PRESENT_PARAMETERS* pPresentParameters);
DXGISwapChain1_Present1_t DXGISwapChain1_Present1_orig = nullptr;

HRESULT STDMETHODCALLTYPE DXGISwapChain1_Present1_hook(
    IDXGISwapChain1* pThis,
    UINT SyncInterval,
    UINT PresentFlags,
    const DXGI_PRESENT_PARAMETERS* pPresentParameters) {
    UINT origSync = SyncInterval;
    if (g_targetFps.load(std::memory_order_relaxed) > 0 &&
        g_disableVsync.load(std::memory_order_relaxed) &&
        !(PresentFlags & DXGI_PRESENT_TEST)) {
        SyncInterval = 0;
    }

    HRESULT hr = DXGISwapChain1_Present1_orig(pThis, SyncInterval, PresentFlags,
                                              pPresentParameters);
    if (hr == DXGI_ERROR_INVALID_CALL && SyncInterval != origSync) {
        hr = DXGISwapChain1_Present1_orig(pThis, origSync, PresentFlags,
                                          pPresentParameters);
    }
    return hr;
}

bool HookDxgiSwapChainPresent() {
    IDXGIFactory4* factory = nullptr;
    HRESULT hr = CreateDXGIFactory2(0, IID_PPV_ARGS(&factory));
    if (FAILED(hr) || !factory) {
        Wh_Log(L"CreateDXGIFactory2 failed: 0x%08lx", static_cast<unsigned long>(hr));
        return false;
    }

    ID3D11Device* device = nullptr;
    ID3D11DeviceContext* context = nullptr;
    hr = D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr,
                           D3D11_CREATE_DEVICE_BGRA_SUPPORT, nullptr, 0,
                           D3D11_SDK_VERSION, &device, nullptr, &context);
    if (FAILED(hr) || !device) {
        factory->Release();
        Wh_Log(L"D3D11CreateDevice(WARP) failed: 0x%08lx", static_cast<unsigned long>(hr));
        return false;
    }

    DXGI_SWAP_CHAIN_DESC1 desc{};
    desc.Width = 2;
    desc.Height = 2;
    desc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    desc.SampleDesc = {1, 0};
    desc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    desc.BufferCount = 2;
    desc.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
    desc.AlphaMode = DXGI_ALPHA_MODE_PREMULTIPLIED;
    desc.Flags = DXGI_SWAP_CHAIN_FLAG_FRAME_LATENCY_WAITABLE_OBJECT;

    IDXGISwapChain1* swapChain = nullptr;
    hr = factory->CreateSwapChainForComposition(device, &desc, nullptr, &swapChain);

    bool hooked = false;
    if (SUCCEEDED(hr) && swapChain) {
        void** vtbl = *reinterpret_cast<void***>(swapChain);
        void* presentAddr = vtbl[8];    // IDXGISwapChain::Present
        void* present1Addr = vtbl[22];  // IDXGISwapChain1::Present1
        swapChain->Release();

        if (Wh_SetFunctionHook(
                presentAddr,
                reinterpret_cast<void*>(DXGISwapChain_Present_hook),
                reinterpret_cast<void**>(&DXGISwapChain_Present_orig))) {
            hooked = true;
        }
        if (present1Addr && present1Addr != presentAddr) {
            Wh_SetFunctionHook(
                present1Addr,
                reinterpret_cast<void*>(DXGISwapChain1_Present1_hook),
                reinterpret_cast<void**>(&DXGISwapChain1_Present1_orig));
        }
        Wh_Log(L"Hooked DXGI Present (%p) and Present1 (%p)", presentAddr, present1Addr);
    } else {
        Wh_Log(L"CreateSwapChainForComposition probe failed: 0x%08lx",
               static_cast<unsigned long>(hr));
    }

    if (context) context->Release();
    device->Release();
    factory->Release();
    return hooked;
}

// ============================================================================
// Settings Loader
// ============================================================================

void LoadSettings() {
    int fps = Wh_GetIntSetting(L"TargetFps");
    if (fps < 0) fps = 0;
    if (fps > 1000) fps = 1000;

    bool smooth = Wh_GetIntSetting(L"SmoothAnimation") != 0;
    bool highFpsWindowTrack = Wh_GetIntSetting(L"HighFpsWindowTracking") != 0;
    bool noVsync = Wh_GetIntSetting(L"DisableVsync") != 0;

    g_targetFps.store(fps, std::memory_order_relaxed);
    g_smoothAnimation.store(smooth, std::memory_order_relaxed);
    g_highFpsWindowTracking.store(highFpsWindowTrack, std::memory_order_relaxed);
    g_disableVsync.store(noVsync, std::memory_order_relaxed);

    ApplyIntervalPatch(fps);
    ApplyWindowScanPatch(fps, highFpsWindowTrack);
    ResetAllWindowPacers();

    Wh_Log(L"Settings loaded: TargetFps=%d, SmoothAnimation=%d, HighFpsWindowTracking=%d, DisableVsync=%d",
           fps, smooth ? 1 : 0, highFpsWindowTrack ? 1 : 0, noVsync ? 1 : 0);
}

}  // namespace

// ============================================================================
// Windhawk Mod Entry Points
// ============================================================================

BOOL Wh_ModInit() {
    Wh_Log(L"Initializing Desktop Migu FPS mod");

    LARGE_INTEGER freq{};
    if (QueryPerformanceFrequency(&freq) && freq.QuadPart > 0) {
        g_qpcFreq = freq.QuadPart;
    }

    FindBinaryTargets();
    LoadSettings();

    if (!Wh_SetFunctionHook(reinterpret_cast<void*>(RedrawWindow),
                            reinterpret_cast<void*>(RedrawWindow_hook),
                            reinterpret_cast<void**>(&RedrawWindow_orig))) {
        Wh_Log(L"Failed to hook RedrawWindow");
        ApplyIntervalPatch(0);
        ApplyWindowScanPatch(0, false);
        return FALSE;
    }

    if (!Wh_SetFunctionHook(reinterpret_cast<void*>(SetWaitableTimer),
                            reinterpret_cast<void*>(SetWaitableTimer_hook),
                            reinterpret_cast<void**>(&SetWaitableTimer_orig))) {
        Wh_Log(L"Failed to hook SetWaitableTimer");
        ApplyIntervalPatch(0);
        ApplyWindowScanPatch(0, false);
        return FALSE;
    }

    HookDxgiSwapChainPresent();

    if (g_petPublishAddr && g_rendererPrintAddr) {
        BOOL ok1 = Wh_SetFunctionHook(
            g_petPublishAddr,
            reinterpret_cast<void*>(PetPublish_hook),
            reinterpret_cast<void**>(&PetPublish_orig));
        BOOL ok2 = Wh_SetFunctionHook(
            g_rendererPrintAddr,
            reinterpret_cast<void*>(RendererPrint_hook),
            reinterpret_cast<void**>(&RendererPrint_orig));
        if (ok1 && ok2) {
            Wh_Log(L"Smooth animation interpolation hooks armed");
        } else {
            Wh_Log(L"Failed to arm interpolation hooks (ok1=%d, ok2=%d)", ok1, ok2);
        }
    } else {
        Wh_Log(L"Interpolation targets not matched; frame pacing & VSync unlock remain active");
    }

    return TRUE;
}

void Wh_ModUninit() {
    Wh_Log(L"Uninitializing Desktop Migu FPS mod");
    ApplyIntervalPatch(0);
    ApplyWindowScanPatch(0, false);
    {
        std::lock_guard<std::mutex> lock(g_windowMutex);
        g_windows.clear();
    }
    {
        std::lock_guard<std::mutex> lock(g_interpMutex);
        g_petStates.clear();
    }
}

void Wh_ModSettingsChanged() {
    Wh_Log(L"Reloading Desktop Migu FPS mod settings");
    LoadSettings();
}
