// C:/Users/Smackd/Desktop/AI/Apex/GETSMACKD_APEX/apex_crashlog.h
// C11 Header / apex_crashlog.h / PS4 Orbis PRX / #GetSmackd Apex Legends

#ifndef APEX_CRASHLOG_H
#define APEX_CRASHLOG_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

// Truncate current run boot.log (preserving prior run in boot_prev.log if present) and start fresh header.
void apex_crashlog_reset(void);

// Record a synchronous, unbuffered breadcrumb to RAM ring buffer and /data/GoldHEN/GetSmackdApex/boot.log.
void apex_crashlog_step(const char* stage, const char* detail);

// Update known eboot base address & title id once resolved by proc_info.
void apex_crashlog_set_target(uintptr_t eboot_base, const char* title_id);

// Dynamically resolve sigaction & module query APIs via libkernel and install crash handlers.
// Returns 0 if signal handlers were installed, -1 otherwise (still leaves breadcrumb tracing active).
int apex_crashlog_install(void);

// Restore prior signal handlers cleanly on unload.
void apex_crashlog_uninstall(void);

#ifdef __cplusplus
}
#endif

#endif // APEX_CRASHLOG_H
