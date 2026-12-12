#ifndef LOGGER_H
#define LOGGER_H

const char *last_log(void);
void log_init(const char *store);
void log_msg(const char *fmt, ...);
void log_close(void);
void notify_ps4(const char *fmt, ...);

#endif // LOGGER_H
