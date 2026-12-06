#include "ota_upload.h"

ota_upload_result_t ota_upload_run(size_t size, size_t capacity, const ota_upload_io_t *io)
{
    uint8_t buffer[4096];
    if (!io || io->header_size == 0 || io->header_size > sizeof(buffer) ||
        size < io->header_size || size > capacity) {
        return OTA_UPLOAD_SIZE;
    }

    // Collect the entire prefix even when TCP splits it across small packets.
    size_t received = 0;
    while (received < io->header_size) {
        if (io->now_ms(io->context) >= io->deadline_ms) {
            return OTA_UPLOAD_EXPIRED;
        }
        const int count = io->receive(io->context, buffer + received, io->header_size - received);
        if (count <= 0 || (size_t)count > io->header_size - received) {
            return OTA_UPLOAD_RECEIVE;
        }
        received += count;
    }
    if (!io->validate(io->context, buffer)) {
        return OTA_UPLOAD_HEADER;
    }
    if (!io->begin(io->context, size)) {
        return OTA_UPLOAD_FLASH;
    }

    ota_upload_result_t result = OTA_UPLOAD_FLASH;
    if (!io->write(io->context, buffer, received)) {
        goto failed;
    }
    while (received < size) {
        if (io->now_ms(io->context) >= io->deadline_ms) {
            result = OTA_UPLOAD_EXPIRED;
            goto failed;
        }
        const size_t remaining = size - received;
        const size_t requested = remaining < sizeof(buffer) ? remaining : sizeof(buffer);
        const int count = io->receive(io->context, buffer, requested);
        if (count <= 0 || (size_t)count > requested) {
            result = OTA_UPLOAD_RECEIVE;
            goto failed;
        }
        if (!io->write(io->context, buffer, count)) {
            goto failed;
        }
        received += count;
    }
    if (io->now_ms(io->context) >= io->deadline_ms) {
        result = OTA_UPLOAD_EXPIRED;
        goto failed;
    }
    // IDF checks the image checksum, appended SHA-256, chip and image format.
    if (!io->finish(io->context)) {
        return OTA_UPLOAD_VERIFY;
    }
    return io->select_boot(io->context) ? OTA_UPLOAD_OK : OTA_UPLOAD_SELECT;

failed:
    io->abort(io->context);
    return result;
}
