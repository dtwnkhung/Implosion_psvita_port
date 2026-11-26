#ifndef IMPLOSION_LOGGER_H
#define IMPLOSION_LOGGER_H

#include <stdarg.h>

#ifdef __cplusplus
extern "C" {
#endif

void impl_log_init(const char *path);
void impl_log_flush(void);
void impl_log_close(void);
void impl_log_vprintf(const char *tag, const char *fmt, va_list ap);
void impl_log_printf(const char *tag, const char *fmt, ...);

#define LOGI(fmt, ...) impl_log_printf("INFO", fmt, ##__VA_ARGS__)
#define LOGW(fmt, ...) impl_log_printf("WARN", fmt, ##__VA_ARGS__)
#define LOGE(fmt, ...) impl_log_printf("ERR ", fmt, ##__VA_ARGS__)
#define LOGD(fmt, ...) impl_log_printf("DBG ", fmt, ##__VA_ARGS__)

#ifdef __cplusplus
}
#endif

#endif // IMPLOSION_LOGGER_H
