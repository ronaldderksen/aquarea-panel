#include "ota_upload.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

typedef struct {
    unsigned char input[10000];
    unsigned char output[10000];
    size_t read, written, available, fragment;
    unsigned writes, begin_count, abort_count, select_count;
    unsigned fail_write;
    bool valid_header, begin_ok, finish_ok, select_ok, active, finished;
    uint64_t time, receive_delay;
    int receive_error;
} fixture_t;

static uint64_t clock_ms(void *context)
{
    return ((fixture_t *)context)->time;
}

static int receive(void *context, void *buffer, size_t size)
{
    fixture_t *fixture = context;
    fixture->time += fixture->receive_delay;
    if (fixture->read >= fixture->available) return fixture->receive_error;
    if (size > fixture->fragment) size = fixture->fragment;
    if (size > fixture->available - fixture->read) size = fixture->available - fixture->read;
    memcpy(buffer, fixture->input + fixture->read, size);
    fixture->read += size;
    return (int)size;
}

static bool validate(void *context, const void *header)
{
    fixture_t *fixture = context;
    assert(fixture->read == 288);
    assert(memcmp(header, fixture->input, 288) == 0);
    assert(fixture->begin_count == 0);
    return fixture->valid_header;
}

static bool begin(void *context, size_t size)
{
    fixture_t *fixture = context;
    assert(size == sizeof(fixture->input));
    ++fixture->begin_count;
    fixture->active = fixture->begin_ok;
    return fixture->begin_ok;
}

static bool write_chunk(void *context, const void *data, size_t size)
{
    fixture_t *fixture = context;
    assert(fixture->active);
    if (++fixture->writes == fixture->fail_write) return false;
    assert(fixture->written + size <= sizeof(fixture->output));
    memcpy(fixture->output + fixture->written, data, size);
    fixture->written += size;
    return true;
}

static bool finish(void *context)
{
    fixture_t *fixture = context;
    assert(fixture->active);
    assert(fixture->written == sizeof(fixture->input));
    assert(memcmp(fixture->input, fixture->output, sizeof(fixture->input)) == 0);
    fixture->active = false;  // Mirrors esp_ota_end(): consumed even on error.
    fixture->finished = fixture->finish_ok;
    return fixture->finish_ok;
}

static void abort_upload(void *context)
{
    fixture_t *fixture = context;
    assert(fixture->active);
    fixture->active = false;
    ++fixture->abort_count;
}

static bool select_boot(void *context)
{
    fixture_t *fixture = context;
    assert(fixture->finished && !fixture->active);
    ++fixture->select_count;
    return fixture->select_ok;
}

static void reset(fixture_t *fixture)
{
    memset(fixture, 0, sizeof(*fixture));
    fixture->available = sizeof(fixture->input);
    fixture->fragment = sizeof(fixture->input);
    fixture->valid_header = fixture->begin_ok = fixture->finish_ok = fixture->select_ok = true;
    for (size_t i = 0; i < sizeof(fixture->input); ++i) fixture->input[i] = (unsigned char)i;
}

static ota_upload_result_t run(fixture_t *fixture)
{
    const ota_upload_io_t io = {
        .context = fixture, .header_size = 288, .deadline_ms = 120000,
        .now_ms = clock_ms, .receive = receive, .validate = validate, .begin = begin,
        .write = write_chunk, .finish = finish, .abort = abort_upload, .select_boot = select_boot,
    };
    return ota_upload_run(sizeof(fixture->input), sizeof(fixture->output), &io);
}

int main(void)
{
    fixture_t fixture;
    const size_t fragments[] = {1, 7, 287, 288, 4096, 10000};
    for (size_t i = 0; i < sizeof(fragments) / sizeof(fragments[0]); ++i) {
        reset(&fixture);
        fixture.fragment = fragments[i];
        assert(run(&fixture) == OTA_UPLOAD_OK);
        assert(fixture.select_count == 1 && fixture.abort_count == 0);
    }

    reset(&fixture);
    fixture.valid_header = false;
    assert(run(&fixture) == OTA_UPLOAD_HEADER);
    assert(fixture.begin_count == 0 && fixture.select_count == 0);

    reset(&fixture);
    fixture.available = 100;
    assert(run(&fixture) == OTA_UPLOAD_RECEIVE);
    assert(fixture.begin_count == 0 && fixture.select_count == 0);

    const int receive_errors[] = {0, -1, -2};
    for (size_t i = 0; i < sizeof(receive_errors) / sizeof(receive_errors[0]); ++i) {
        reset(&fixture);
        fixture.available = 3000;
        fixture.receive_error = receive_errors[i];
        assert(run(&fixture) == OTA_UPLOAD_RECEIVE);
        assert(fixture.abort_count == 1 && fixture.select_count == 0);
    }

    for (unsigned failure = 1; failure <= 4; ++failure) {
        reset(&fixture);
        fixture.fail_write = failure;
        assert(run(&fixture) == OTA_UPLOAD_FLASH);
        assert(fixture.abort_count == 1 && fixture.select_count == 0);
    }

    reset(&fixture);
    fixture.begin_ok = false;
    assert(run(&fixture) == OTA_UPLOAD_FLASH);
    assert(fixture.abort_count == 0 && fixture.select_count == 0);

    reset(&fixture);
    fixture.finish_ok = false;
    assert(run(&fixture) == OTA_UPLOAD_VERIFY);
    assert(fixture.abort_count == 0 && fixture.select_count == 0);

    reset(&fixture);
    fixture.select_ok = false;
    assert(run(&fixture) == OTA_UPLOAD_SELECT);
    assert(fixture.select_count == 1 && fixture.abort_count == 0);

    reset(&fixture);
    fixture.time = 120000;
    assert(run(&fixture) == OTA_UPLOAD_EXPIRED);
    assert(fixture.begin_count == 0 && fixture.select_count == 0);

    reset(&fixture);
    fixture.receive_delay = 50000;
    assert(run(&fixture) == OTA_UPLOAD_EXPIRED);
    assert(fixture.abort_count == 1 && fixture.select_count == 0);

    const ota_upload_io_t io = {.header_size = 288};
    assert(ota_upload_run(0, 10000, &io) == OTA_UPLOAD_SIZE);
    assert(ota_upload_run(287, 10000, &io) == OTA_UPLOAD_SIZE);
    assert(ota_upload_run(10001, 10000, &io) == OTA_UPLOAD_SIZE);

    puts("OTA host tests passed: fragmentation, interrupted uploads, flash/verification errors, and deadline.");
    return 0;
}
