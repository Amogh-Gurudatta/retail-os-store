#ifndef LOG_H
#define LOG_H

enum { LL_DEBUG = 0, LL_INFO = 1, LL_WARN = 2, LL_ERROR = 3 };

void log_init(const char *tag, int min_level);
void log_set_level(int min_level);
void logmsg(int level, const char *fmt, ...) __attribute__((format(printf, 2, 3)));

#define LOGD(...) logmsg(LL_DEBUG, __VA_ARGS__)
#define LOGI(...) logmsg(LL_INFO, __VA_ARGS__)
#define LOGW(...) logmsg(LL_WARN, __VA_ARGS__)
#define LOGE(...) logmsg(LL_ERROR, __VA_ARGS__)

#endif
