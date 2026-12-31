#ifndef ALR_ACCESS_FILE_HASH_H
#define ALR_ACCESS_FILE_HASH_H

#include <stdbool.h>
#include <stdint.h>

#define ALR_FILE_HASH_BYTES 32U

/* The SHA-256 hash and the size of a file. It reads the full file, so use it only for a program file. */
bool alr_file_hash(const char *path, uint8_t hash[ALR_FILE_HASH_BYTES], uint64_t *size);

#endif
