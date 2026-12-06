#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

// The transport owns its receive timeout. Negative/zero reads fail the upload.
// finish() consumes the flash handle even on failure; select_boot() is last.
typedef struct {
    void *context;
    size_t header_size;
    uint64_t deadline_ms;
    uint64_t (*now_ms)(void *context);
    int (*receive)(void *context, void *buffer, size_t size);
    bool (*validate)(void *context, const void *header);
    bool (*begin)(void *context, size_t size);
    bool (*write)(void *context, const void *buffer, size_t size);
    bool (*finish)(void *context);
    void (*abort)(void *context);
    bool (*select_boot)(void *context);
} ota_upload_io_t;

typedef enum {
    OTA_UPLOAD_OK,
    OTA_UPLOAD_SIZE,
    OTA_UPLOAD_RECEIVE,
    OTA_UPLOAD_EXPIRED,
    OTA_UPLOAD_HEADER,
    OTA_UPLOAD_FLASH,
    OTA_UPLOAD_VERIFY,
    OTA_UPLOAD_SELECT,
} ota_upload_result_t;

ota_upload_result_t ota_upload_run(size_t size, size_t capacity, const ota_upload_io_t *io);
