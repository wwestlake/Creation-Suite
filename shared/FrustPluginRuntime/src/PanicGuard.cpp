#include "creation/frust/PanicGuard.h"

#include <frust_plugin_host/FrustPluginHost.h>

#include <cstdio>
#include <cstdlib>
#include <mutex>
#include <type_traits>
#include <utility>

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

namespace creation::frust
{
namespace
{
constexpr SIZE_T guardStackBytes = 2u * 1024u * 1024u;

struct GuardState
{
    LPVOID hostFiber = nullptr;
    LPVOID workerFiber = nullptr;
    void (*invoke)(void*) = nullptr;
    void* context = nullptr;
    int depth = 0;               // 1 while a guarded invocation runs; nested calls do not increase the recoverable depth
    int nested = 0;              // guarded calls made while one was already running
    bool faulted = false;
    InvocationFault fault;
    std::string label;
    std::string pendingMessage;  // text FRust printed since the invocation began
};

thread_local GuardState guard;

std::mutex handlerMutex;
PanicHandler customHandler;

PanicAction DefaultHandler(const PanicInfo& info)
{
    std::fprintf(stderr, "FRust panic in '%s' (exit %d): %s\n", info.label.c_str(), info.exitCode, info.message.c_str());
    return info.recoverable ? PanicAction::terminateInvocation : PanicAction::terminateProcess;
}

PanicHandler CurrentHandler()
{
    std::lock_guard lock(handlerMutex);
    return customHandler;
}

void CALLBACK WorkerMain(void*)
{
    for (;;) {
        guard.invoke(guard.context);
        guard.depth = 2; // finished normally: tell RunGuarded (depth 2 means "returned")
        SwitchToFiber(guard.hostFiber);
    }
}

extern "C" void PanicPrint(const char* message)
{
    if (message == nullptr) return;
    std::fputs(message, stderr);
    if (guard.depth == 1) guard.pendingMessage += message;
}

// Compiled FRust code calls this with the source position before each expression, as a hook for debuggers. An embedding
// application has no debugger attached, so it does nothing.
extern "C" void DebugTick(int, int) {}

[[noreturn]] void EndProcess(int code)
{
    std::fflush(stderr);
    std::exit(code);
}

extern "C" [[noreturn]] void PanicExit(int code)
{
    PanicInfo info;
    info.exitCode = code;
    info.message = guard.pendingMessage;
    info.label = guard.label;
    info.recoverable = guard.depth == 1 && guard.nested == 0 && guard.workerFiber != nullptr;
    while (!info.message.empty() && (info.message.back() == '\n' || info.message.back() == '\r')) info.message.pop_back();

    PanicAction action = info.recoverable ? PanicAction::terminateInvocation : PanicAction::terminateProcess;
    try {
        const auto handler = CurrentHandler();
        action = handler ? handler(info) : DefaultHandler(info);
    } catch (...) {
        action = info.recoverable ? PanicAction::terminateInvocation : PanicAction::terminateProcess;
    }
    if (action == PanicAction::terminateProcess || !info.recoverable) EndProcess(code);

    guard.faulted = true;
    guard.fault.exitCode = code;
    guard.fault.message = info.message;
    SwitchToFiber(guard.hostFiber); // never returns: the worker fiber is deleted by RunGuarded
    EndProcess(code);               // unreachable
}

LPVOID HostFiber()
{
    return IsThreadAFiber() ? GetCurrentFiber() : ConvertThreadToFiber(nullptr);
}
} // namespace

void SetPanicHandler(PanicHandler handler)
{
    std::lock_guard lock(handlerMutex);
    customHandler = std::move(handler);
}

void InstallPanicSupport()
{
    static std::once_flag once;
    std::call_once(once, [] {
        frust_plugin_register_host_function("frust_print_str", reinterpret_cast<void*>(&PanicPrint));
        frust_plugin_register_host_function("exit", reinterpret_cast<void*>(&PanicExit));
        frust_plugin_register_host_function("frust_dbg_tick", reinterpret_cast<void*>(&DebugTick));
    });
}

std::optional<InvocationFault> RunGuarded(const std::string& label, void (*invoke)(void*), void* context)
{
    if (guard.depth != 0) { // a guarded invocation is already running on this thread: run directly, panics end the process
        ++guard.nested;
        invoke(context);
        --guard.nested;
        return std::nullopt;
    }
    const auto host = HostFiber();
    if (host == nullptr) { // fibers unavailable: no recovery, behave as an unguarded call
        invoke(context);
        return std::nullopt;
    }
    if (guard.workerFiber == nullptr) guard.workerFiber = CreateFiber(guardStackBytes, WorkerMain, nullptr);
    if (guard.workerFiber == nullptr) {
        invoke(context);
        return std::nullopt;
    }
    guard.hostFiber = host;
    guard.invoke = invoke;
    guard.context = context;
    guard.label = label;
    guard.pendingMessage.clear();
    guard.faulted = false;
    guard.depth = 1;
    SwitchToFiber(guard.workerFiber);
    guard.depth = 0;
    if (!guard.faulted) return std::nullopt; // the worker stays alive and is reused by the next invocation
    DeleteFiber(guard.workerFiber);          // abandon the faulted stack; nothing on it is resumed or unwound
    guard.workerFiber = nullptr;
    return std::exchange(guard.fault, {});
}
} // namespace creation::frust
