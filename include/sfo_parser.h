#ifndef SFO_PARSER_H
#define SFO_PARSER_H

#include <stdbool.h>
#include <stddef.h>

// Extract a UTF-8 string value (e.g., "TITLE", "TITLE_ID", "MAINTITLE") from a PS4 param.sfo file
bool sfo_read_string(const char *sfo_path, const char *key, char *out_val, size_t max_len);

#endif // SFO_PARSER_H
