#ifndef AI_DETECT_H
#define AI_DETECT_H

#include <stdint.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

void ai_start(void);

int ai_make_json(char *out, size_t cap);

void ai_submit(
    const uint8_t *frame,
    size_t frame_bytes,
    int width,
    int height
);

#ifdef __cplusplus
}
#endif

#endif
