#pragma once

#include <functional>
#include <optional>
#include <string>
#include <type_traits>

namespace creation::frust
{
// Optional panic handling for applications that embed FRust (editor, Player, Server and the other Suite apps).
//
// Compiled FRust code reports a runtime violation (an out-of-bounds Array or Vector access, a failed refinement) by printing
// a message and calling exit(1). Standalone FRust programs keep exactly that behavior. Inside an embedding application the
// plugin runtime routes that exit to the handler below instead, so the host process can survive.
//
// Recovery model. An invocation that may panic runs through RunGuarded on a separate stack. When it panics, the handler
// runs on the faulting thread and then that stack is abandoned and freed: execution never resumes at the invalid operation
// and no FRust frame is returned into. FRust memory allocated by the abandoned invocation is not reclaimed, and the module's
// own state may be half-updated, so a handler normally disables the module (see PanicInfo::label).
//
// What makes recovery unsafe, and therefore falls back to ending the process: a panic outside any RunGuarded invocation, or
// inside a nested one (a host function that called back into FRust while a guarded invocation was already running, which
// would abandon the host's own frames and any locks they hold). PanicInfo::recoverable reports this.
//
// Hardware faults (division by zero, access violations) are not panics and are not handled here.
struct PanicInfo
{
    int exitCode = 1;            // the argument FRust passed to exit()
    std::string message;         // what FRust printed before exiting, e.g. "frust: Vector index out of bounds"
    std::string label;           // the label given to RunGuarded, typically the plugin or behavior key
    bool recoverable = false;    // true when the invocation can be abandoned without ending the process
};

enum class PanicAction
{
    terminateInvocation, // abandon the offending invocation and return to RunGuarded's caller (only if recoverable)
    terminateProcess     // end the host process, as a standalone FRust program would
};

// A handler may log, record, mark a module disabled or apply any application policy. It runs on the faulting thread, on the
// invocation's stack, before it is abandoned. It must not call back into FRust, and it cannot resume execution: its only
// result is one of the two actions above. Returning terminateInvocation for an unrecoverable panic ends the process.
using PanicHandler = std::function<PanicAction(const PanicInfo&)>;

// Replaces the process-wide handler. An empty handler restores the default: log to stderr, terminate the invocation when it
// is recoverable and the process otherwise.
void SetPanicHandler(PanicHandler handler);

struct InvocationFault
{
    int exitCode = 1;
    std::string message;
};

// Runs `invoke(context)` so a FRust panic inside it ends only this invocation. `invoke` must only call into FRust (hook
// pointers, plugin events) and keep no objects with destructors alive on its stack, since an abandoned stack is not unwound.
// Returns std::nullopt on success, or the fault if the invocation was terminated. `label` identifies the module for the handler.
[[nodiscard]] std::optional<InvocationFault> RunGuarded(const std::string& label, void (*invoke)(void*), void* context);

template <typename Function>
[[nodiscard]] std::optional<InvocationFault> RunGuarded(const std::string& label, Function&& function)
{
    return RunGuarded(label, [](void* context) { (*static_cast<std::remove_reference_t<Function>*>(context))(); }, &function);
}

// Routes frust_print_str and exit from plugins to the panic machinery. Idempotent; PluginRuntime calls it on construction.
void InstallPanicSupport();
} // namespace creation::frust
