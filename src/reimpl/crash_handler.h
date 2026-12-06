#ifndef IMPLOSION_CRASH_HANDLER_H
#define IMPLOSION_CRASH_HANDLER_H

#ifdef __cplusplus
extern "C" {
#endif

// Installs a lock-free user-mode kubridge v0.3+ exception handler for DATA_ABORT,
// PREFETCH_ABORT, and UNDEFINED_INSTRUCTION. Safely no-ops if kubridge < v0.3 or
// running under Vita3K without the weak NID resolved.
void crash_handler_install(void);

#ifdef __cplusplus
}
#endif

#endif // IMPLOSION_CRASH_HANDLER_H
