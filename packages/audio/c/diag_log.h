#ifndef BYM_DIAG_LOG_H
#define BYM_DIAG_LOG_H

#ifdef __cplusplus
extern "C" {
#endif

void bym_log_open(const char *path);
void bym_log_write(const char *tag, const char *msg);
void bym_log_close(void);

#ifdef __cplusplus
}
#endif

#endif
