#include "memory.h"
#include "aurora_events.h"
#include "hle/audio/ax_dsp.h"
#include "gx_thread.h"
#include "hle_stubs.h"
#include "ppc_runtime.h"
#include "runtime_log.h"
#include "system_bridge.h"

#include <cstdlib>
#include <cstdio>
#include <cstdint>
#include <string>
#include <chrono>
#include <thread>

namespace {

static std::string ReadGuestStringSafe(uint32_t addr)
{
    if (addr == 0) {
        return "";
    }
    std::string out;
    out.reserve(64);
    try {
        for (size_t i = 0; i < 512; ++i) {
            uint8_t b = Memory::Read8(addr + static_cast<uint32_t>(i));
            if (b == 0) break;
            out.push_back(static_cast<char>(b));
        }
    } catch (const Memory::AccessViolation&) {
        out = "<invalid_guest_ptr>";
    }
    return out;
}

} // namespace

// 0x8012E5A4 -> PPCHalt
extern "C" void PPCHalt_8006C020()
{
    // A halt is never a clean shutdown: the guest reaches it after OSPanic or an
    // unrecoverable OS error. Report it like every other fatal path so the run
    // folder gets the same artifact set, and exit non-zero.
    RT_LOGF(RT_TAG_OS, "PPCHalt called, exiting process\n");
    std::fflush(stderr);
    RuntimeCrash::WriteCrashArtifacts("halt", "The guest executed PPCHalt.");
    SetRuntimeExitCode(EXIT_FAILURE);
    ShowRuntimeFatalPopup("the guest operating system halted the console",
                          "Wii Sports Resort executed PPCHalt, which the console only reaches after an "
                          "unrecoverable error.");
    MarkFatalErrorReported();
    std::exit(EXIT_FAILURE);
}

PPC_NATIVE_OVERRIDE_VOID(8006C020, PPCHalt_8006C020, (), ());

// 0x801A2660 -> OS::Panic
extern "C" void OS__Panic_80047150_Cpu(CpuContext* ctx)
{
    const uint32_t file_ptr = ctx ? ctx->gpr[3] : 0;
    const int line = ctx ? static_cast<int>(ctx->gpr[4]) : 0;
    const uint32_t fmt_ptr = ctx ? ctx->gpr[5] : 0;

    const std::string file = ReadGuestStringSafe(file_ptr);
    const std::string fmt = ReadGuestStringSafe(fmt_ptr);

    std::fprintf(stderr, "\n\n");
    std::fprintf(stderr, "========================================\n");
    RT_LOGF(RT_TAG_OS, "OS::Panic called!\n");
    std::fprintf(stderr, "========================================\n");
    RT_LOGF(RT_TAG_OS, "Location: %s:%d\n", file.empty() ? "<null>" : file.c_str(), line);
    if (!fmt.empty()) {
        RT_LOGF(RT_TAG_OS, "Message: %s\n", fmt.c_str());
    }
    std::fprintf(stderr, "========================================\n");
    std::fflush(stderr);
    
    RT_LOGF(RT_TAG_OS, "Dumping CPU state...\n");
    std::fflush(stderr);
    
    
    RT_LOGF(RT_TAG_OS, "CPU registers:\n");
    if (ctx) {
        std::fprintf(stderr, "  PC: 0x%08X  LR: 0x%08X  CTR: 0x%08X\n", ctx->pc, ctx->lr, ctx->ctr);
        std::fprintf(stderr, "  r1: 0x%08X  r2: 0x%08X  r13: 0x%08X\n", ctx->gpr[1], ctx->gpr[2], ctx->gpr[13]);
        std::fprintf(stderr, "  r3: 0x%08X  r4: 0x%08X  r5: 0x%08X\n", ctx->gpr[3], ctx->gpr[4], ctx->gpr[5]);
    } else {
        std::fprintf(stderr, "  (CPU context is NULL)\n");
    }
    
    std::fprintf(stderr, "========================================\n");
    RT_LOGF(RT_TAG_OS, "Flushing output and exiting...\n");
    std::fflush(stderr);
    std::fflush(stdout);

    std::string details = "Wii Sports Resort reported an OS panic";
    if (!file.empty()) {
        details += " at ";
        details += file;
        details += ":";
        details += std::to_string(line);
    }
    if (!fmt.empty()) {
        details += "\n\n";
        details += fmt;
    }
    RuntimeCrash::WriteCrashArtifacts("panic", details);
    SetRuntimeExitCode(EXIT_FAILURE);
    ShowRuntimeFatalPopup("the guest operating system reported a panic", details);
    MarkFatalErrorReported();

    // Give extra time for output to flush with PowerShell redirection
    std::this_thread::sleep_for(std::chrono::milliseconds(200));
    
    std::exit(EXIT_FAILURE);
}

PPC_NATIVE_OVERRIDE_VOID(80047150, OS__Panic_80047150_Cpu, (CpuContext* ctx), (ctx));

// 0x801A8A80 -> OSResetSystem
extern "C" uint32_t OSResetSystem()
{
    RT_LOGF(RT_TAG_OS, "OSResetSystem: simulating console reset\n");
    std::fflush(stderr);
    // The GX thread and the AX mix worker hold resolved host pointers into the
    // guest regions; they must be stopped before those mappings are torn down.
    GxThread::Stop();
    AxDspHle::ShutdownMixWorker();
    Memory::Reset();
    SetRuntimeExitCode(0);
    std::exit(EXIT_SUCCESS);
    return 0; // unreachable, but keeps the signature consistent with callers
}

PPC_NATIVE_OVERRIDE(8004CE50, OSResetSystem, uint32_t, (), ());

// 0x801AE58C -> exit(int status)
extern "C" uint32_t Exit_80052460(int status)
{
    RT_LOGF(RT_TAG_OS, "exit(status=%d) called via 0x80052460\n", status);
    std::fflush(stderr);
    if (status != 0) {
        const std::string details =
            "Wii Sports Resort called exit(" + std::to_string(status) + ").";
        RuntimeCrash::WriteCrashArtifacts("exit", details);
        ShowRuntimeFatalPopup("the game exited with an error status", details);
        MarkFatalErrorReported();
    }
    GxThread::Stop();
    SetRuntimeExitCode(status);
    std::exit(status);
    return static_cast<uint32_t>(status);
}

PPC_NATIVE_OVERRIDE(80052460, Exit_80052460, uint32_t, (int status), (status));

namespace {

[[noreturn]] void CleanExitToHostMenu(const char* apiName, uint32_t arg0 = 0, uint32_t arg1 = 0, bool hasTitleId = false) {
    if (hasTitleId) {
        RT_LOGF(RT_TAG_OS, "%s(0x%08X-%08X): external Wii Menu/Channel launch is not available in standalone recompilation; exiting cleanly\n",
                apiName, arg0, arg1);
    } else {
        RT_LOGF(RT_TAG_OS, "%s: Wii Menu/shutdown requested; exiting cleanly\n", apiName);
    }
    std::fflush(stderr);
    std::fflush(stdout);
    ExitForAuroraWindowClose();
}

} // namespace

extern "C" void OS__ShutdownSystem_HLE_8004c800() { CleanExitToHostMenu("OS::ShutdownSystem"); }
PPC_NATIVE_OVERRIDE_VOID(8004C800, OS__ShutdownSystem_HLE_8004c800, (), ());

extern "C" void __OSReturnToMenu_HLE_8004c920() { CleanExitToHostMenu("__OSReturnToMenu"); }
PPC_NATIVE_OVERRIDE_VOID(8004C920, __OSReturnToMenu_HLE_8004c920, (), ());

extern "C" void OSReturnToMenu_HLE_8004cbb0() { CleanExitToHostMenu("OSReturnToMenu"); }
PPC_NATIVE_OVERRIDE_VOID(8004CBB0, OSReturnToMenu_HLE_8004cbb0, (), ());

extern "C" void OSReturnToDataManager_HLE_8004cbf0() { CleanExitToHostMenu("OSReturnToDataManager"); }
PPC_NATIVE_OVERRIDE_VOID(8004CBF0, OSReturnToDataManager_HLE_8004cbf0, (), ());

extern "C" void OSReturnToSetting_HLE_8004cc30() { CleanExitToHostMenu("OSReturnToSetting"); }
PPC_NATIVE_OVERRIDE_VOID(8004CC30, OSReturnToSetting_HLE_8004cc30, (), ());

extern "C" void OS__ReturnToMenuForError_HLE_8004cd10() { CleanExitToHostMenu("OS::__ReturnToMenuForError"); }
PPC_NATIVE_OVERRIDE_VOID(8004CD10, OS__ReturnToMenuForError_HLE_8004cd10, (), ());

extern "C" void __OSLaunchMenu_HLE_800483e0() { CleanExitToHostMenu("__OSLaunchMenu"); }
PPC_NATIVE_OVERRIDE_VOID(800483E0, __OSLaunchMenu_HLE_800483e0, (), ());

extern "C" void OS__LaunchTitle_HLE_80051d70(uint32_t titleHi, uint32_t titleLo) {
    CleanExitToHostMenu("OS::__LaunchTitle", titleHi, titleLo, true);
}
PPC_NATIVE_OVERRIDE_VOID(80051D70, OS__LaunchTitle_HLE_80051d70, (uint32_t titleHi, uint32_t titleLo), (titleHi, titleLo));
