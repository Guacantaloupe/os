#ifndef KERNEL_USER_FREESTANDING_STRING_H
#define KERNEL_USER_FREESTANDING_STRING_H

#include <stddef.h>

void *memcpy(void *destination, const void *source, size_t count);
void *memmove(void *destination, const void *source, size_t count);
void *memset(void *destination, int value, size_t count);
int memcmp(const void *left, const void *right, size_t count);
size_t strlen(const char *string);
char *strchr(const char *string, int value);
char *strcpy(char *destination, const char *source);
char *strcat(char *destination, const char *source);
int strcmp(const char *left, const char *right);
int strncmp(const char *left, const char *right, size_t count);
char *strncpy(char *destination, const char *source, size_t count);
char *strncat(char *destination, const char *source, size_t count);

#endif
