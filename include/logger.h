#ifndef LOGGER_H
#define LOGGER_H

void log_init(const char *usb_root);
void log_msg(const char *fmt, ...);
void log_close(void);
void notify_ps4(const char *fmt, ...);

#endif // LOGGER_H
