#ifndef COMMON_H
#define COMMON_H
#include <stdint.h>

#define loop(n)                                                                \
	int i;                                                                 \
	for (i = 0; i < (n); i++)

#define MIN(a, b) ((a) < (b) ? (a) : (b))
#define MAX(a, b) ((a) > (b) ? (a) : (b))
#define ABS(x) ((x) < 0 ? -(x) : (x))

// 数组元素个数
#define ARRAY_SIZE(arr) (sizeof(arr) / sizeof((arr)[0]))

#define bool uint8_t
#define true 1
#define false 0

#define offsetof(type, member) ((uint32_t)(&(((type *)0)->member)))

static inline void memcpy(uint8_t *dst, const uint8_t *src, uint32_t size)
{
	for (uint32_t i = 0; i < size; i++)
		dst[i] = src[i];
}

static inline void memzero(uint8_t *src, uint32_t size)
{
	for (uint32_t i = 0; i < size; i++)
		src[i] = 0;
}

static inline int streq(const char *a, const char *b)
{
	while (*a && *a == *b) {
		a++;
		b++;
	}
	return *a == *b;
}

#endif
