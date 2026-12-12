#pragma once
#include <stdint.h>
#include <stdbool.h>
bool phone_active(void);
void phone_start(void);
void phone_key(uint32_t key);
void phone_send(const char *path);
bool phone_sending(void);
