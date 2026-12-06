#ifndef IMPLOSION_BIONIC_SYS_H
#define IMPLOSION_BIONIC_SYS_H

#include <stdarg.h>
#include <stdint.h>
#include <time.h>
#include <sys/time.h>

#ifdef __cplusplus
extern "C" {
#endif

int bionic_android_log_write(int prio, const char *tag, const char *text);
int bionic_android_log_vprint(int prio, const char *tag, const char *fmt, va_list ap);
int bionic_android_log_print(int prio, const char *tag, const char *fmt, ...);

int bionic_clock_gettime(int clock_id, struct timespec *tp);
int bionic_clock_getres(int clock_id, struct timespec *res);
int bionic_gettimeofday(struct timeval *tv, void *tz);
int bionic_nanosleep(const struct timespec *req, struct timespec *rem);
int bionic_usleep(unsigned int usec);
int bionic_sched_yield(void);

int bionic_system_property_get(const char *name, char *value);
long bionic_sysconf(int name);
unsigned long bionic_getauxval(unsigned long type);
int bionic_uname(void *buf);
int bionic_getpid(void);
int bionic_gettid(void);
int bionic_getuid(void);
int bionic_prctl(int option, ...);
long bionic_syscall(long number, ...);
int bionic_sigaction(int signum, const void *act, void *oldact);
void *bionic_bsd_signal(int signum, void *handler);
int bionic_sigsuspend(const void *mask);
int bionic_raise(int sig);
int bionic_kill(int pid, int sig);
int bionic_tgkill(int tgid, int tid, int sig);
int bionic_getpriority(int which, int who);
int bionic_setpriority(int which, int who, int prio);
int bionic_sched_get_priority_min(int policy);
int bionic_sched_get_priority_max(int policy);

void *bionic_dlopen(const char *filename, int flags);
void *bionic_dlsym(void *handle, const char *symbol);
int bionic_dlclose(void *handle);
const char *bionic_dlerror(void);
int bionic_dladdr(const void *addr, void *info);

void bionic_stack_chk_fail(void);
void bionic_abort(void);
void bionic_exit(int status);
int bionic_cxa_atexit(void (*func)(void *), void *arg, void *dso_handle);
void bionic_cxa_finalize(void *dso_handle);
void *bionic_gnu_Unwind_Find_exidx(void *pc, int *pcount);

extern uintptr_t bionic_stack_chk_guard;
extern char **bionic_environ;

char *bionic_getenv(const char *name);
int bionic_setenv(const char *name, const char *value, int overwrite);
int bionic_unsetenv(const char *name);
int bionic_putenv(char *string);

#ifdef __cplusplus
}
#endif

#endif // IMPLOSION_BIONIC_SYS_H
