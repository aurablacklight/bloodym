#include <stdint.h>

int32_t bym_cred_load(uint8_t *out, int32_t cap) {
    (void)out;
    (void)cap;
    return -1;
}

int32_t bym_cred_save(const uint8_t *data, int32_t len) {
    (void)data;
    (void)len;
    return 0;
}

int32_t bym_cred_clear(void) {
    return 0;
}
