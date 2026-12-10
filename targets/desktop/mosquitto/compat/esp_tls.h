#pragma once

/* TCP-only native adapter. TLS is disabled on every panel target at this stage.
 * These branches must fail if called; they must never downgrade a TLS request. */
#include <errno.h>
#include <stddef.h>
#include <sys/types.h>
typedef struct { int unused; } esp_tls_cfg_server_t;
typedef struct { int unused; } esp_tls_t;
static inline esp_tls_t *esp_tls_init(void) { errno = ENOTSUP; return NULL; }
static inline int esp_tls_server_session_create(const esp_tls_cfg_server_t *config, int socket, esp_tls_t *tls)
{
    (void)config; (void)socket; (void)tls;
    errno = ENOTSUP;
    return -1;
}
static inline ssize_t esp_tls_conn_read(esp_tls_t *tls, void *buffer, size_t count)
{
    (void)tls; (void)buffer; (void)count;
    errno = ENOTSUP;
    return -1;
}
static inline ssize_t esp_tls_conn_write(esp_tls_t *tls, const void *buffer, size_t count)
{
    (void)tls; (void)buffer; (void)count;
    errno = ENOTSUP;
    return -1;
}
static inline void esp_tls_server_session_delete(esp_tls_t *tls) { (void)tls; }
