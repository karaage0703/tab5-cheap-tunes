#include "board_audio.h"
#include "driver/usb_serial_jtag.h"
#include "esp_crc.h"
#include "esp_heap_caps.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum {
    SAMPLE_RATE = 48000,
    CHANNELS = 2,
    BLOCK_FRAMES = 256,
    LEAD_FRAMES = SAMPLE_RATE / 4,
    TAIL_FRAMES = SAMPLE_RATE / 2,
    IO_TIMEOUT_MS = 250,
    LOAD_CHUNK_BYTES = 4096,
    LOAD_MAX_BYTES = 22 * SAMPLE_RATE * sizeof(int16_t),
    LOAD_CHUNK_TIMEOUT_MS = 5000,
};

static bool send_bytes(const void *data, size_t size)
{
    return usb_serial_jtag_write_bytes(data, size, pdMS_TO_TICKS(2000)) == (int)size;
}

static void send_line(const char *line)
{
    send_bytes(line, strlen(line));
}

static void send_capture(const int16_t *recording, size_t byte_count)
{
    const uint8_t *pcm = (const uint8_t *)recording;
    uint32_t crc = esp_crc32_le(0, pcm, byte_count);
    char header[96];
    int len = snprintf(header, sizeof(header), "\nTAB5PCM 1 %d %d %zu %08lx\n",
                       SAMPLE_RATE, CHANNELS, byte_count, (unsigned long)crc);
    if (!send_bytes(header, len)) return;
    for (size_t offset = 0; offset < byte_count; offset += 1024) {
        size_t remaining = byte_count - offset;
        if (!send_bytes(pcm + offset, remaining < 1024 ? remaining : 1024)) return;
    }
    send_line("\nTAB5 DONE\n");
    usb_serial_jtag_wait_tx_done(pdMS_TO_TICKS(2000));
}

static bool transfer_block(i2s_chan_handle_t tx, i2s_chan_handle_t rx,
                           const int16_t *output, int16_t *input, size_t size)
{
    size_t count = 0;
    if (i2s_channel_write(tx, output, size, &count, IO_TIMEOUT_MS) != ESP_OK || count != size) {
        return false;
    }
    return !rx || (i2s_channel_read(rx, input, size, &count, IO_TIMEOUT_MS) == ESP_OK && count == size);
}

static void play_pcm(i2s_chan_handle_t tx, i2s_chan_handle_t rx,
                     const int16_t *source, size_t source_frames)
{
    const size_t lead = rx ? LEAD_FRAMES : 0;
    const size_t frames = lead + source_frames + TAIL_FRAMES;
    const size_t blocks = (frames + BLOCK_FRAMES - 1) / BLOCK_FRAMES;
    int16_t output[BLOCK_FRAMES * CHANNELS];
    const size_t byte_count = blocks * sizeof(output);
    int16_t *recording = NULL;
    if (rx) {
        recording = heap_caps_malloc(byte_count, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
        if (!recording) {
            send_line("\nTAB5 ERR NO_PSRAM\n");
            return;
        }
        if (i2s_channel_enable(rx) != ESP_OK) {
            free(recording);
            send_line("\nTAB5 ERR RX_ENABLE\n");
            return;
        }
    }

    bool ok = true;
    for (size_t block = 0; block < blocks; ++block) {
        for (size_t i = 0; i < BLOCK_FRAMES; ++i) {
            size_t frame = block * BLOCK_FRAMES + i;
            int16_t sample = 0;
            if (frame >= lead && frame - lead < source_frames) {
                sample = source[frame - lead];
            }
            output[i * CHANNELS] = sample;
            output[i * CHANNELS + 1] = sample;
        }
        int16_t *input = rx ? recording + block * BLOCK_FRAMES * CHANNELS : NULL;
        if (!transfer_block(tx, rx, output, input, sizeof(output))) {
            ok = false;
            break;
        }
    }

    if (rx && i2s_channel_disable(rx) != ESP_OK) ok = false;
    if (!ok) {
        send_line("\nTAB5 ERR I2S_TRANSFER\n");
    } else if (recording) {
        send_capture(recording, byte_count);
    } else {
        send_line("\nTAB5 DONE\n");
    }
    free(recording);
}

static bool read_load_chunk(uint8_t *data, size_t bytes)
{
    const TickType_t start = xTaskGetTickCount();
    const TickType_t timeout = pdMS_TO_TICKS(LOAD_CHUNK_TIMEOUT_MS);
    while (bytes > 0) {
        TickType_t elapsed = xTaskGetTickCount() - start;
        if (elapsed >= timeout) return false;
        int count = usb_serial_jtag_read_bytes(data, bytes, timeout - elapsed);
        if (count <= 0) return false;
        data += count;
        bytes -= count;
    }
    return true;
}

static size_t load_pcm(const char *args, int16_t **loaded)
{
    char *end;
    unsigned long bytes = strtoul(args, &end, 10);
    if (*args < '0' || *args > '9' || *end != ' ' || bytes == 0 ||
        bytes > LOAD_MAX_BYTES || bytes % sizeof(int16_t) != 0 ||
        strlen(end + 1) != 8 || strspn(end + 1, "0123456789abcdefABCDEF") != 8) {
        send_line("\nTAB5 ERR LOAD_FORMAT\n");
        return 0;
    }
    uint32_t expected_crc = strtoul(end + 1, NULL, 16);

    uint8_t *pcm = heap_caps_malloc(bytes, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!pcm) {
        send_line("\nTAB5 ERR NO_PSRAM\n");
        return 0;
    }

    // The host waits for one credit per chunk so the USB RX ring cannot overrun.
    uint32_t crc = 0;
    for (size_t offset = 0; offset < bytes; offset += LOAD_CHUNK_BYTES) {
        size_t remaining = bytes - offset;
        size_t chunk = remaining < LOAD_CHUNK_BYTES ? remaining : LOAD_CHUNK_BYTES;
        send_line(offset == 0 ? "\nTAB5 READY 4096\n" : "\nTAB5 NEXT\n");
        if (!read_load_chunk(pcm + offset, chunk)) {
            free(pcm);
            send_line("\nTAB5 ERR LOAD_TIMEOUT\n");
            return 0;
        }
        crc = esp_crc32_le(crc, pcm + offset, chunk);
    }
    if (crc != expected_crc) {
        free(pcm);
        send_line("\nTAB5 ERR LOAD_CRC\n");
        return 0;
    }
    *loaded = (int16_t *)pcm;
    send_line("\nTAB5 ACK\n");
    return bytes / sizeof(int16_t);
}

void app_main(void)
{
    i2s_chan_handle_t tx, rx;
    esp_err_t audio = board_init_capture(&tx, &rx);
    bool mic_ready = audio == ESP_OK && board_init_microphones() == ESP_OK;
    usb_serial_jtag_driver_config_t usb_config = {
        .tx_buffer_size = 8192, .rx_buffer_size = 2 * LOAD_CHUNK_BYTES,
    };
    ESP_ERROR_CHECK(usb_serial_jtag_driver_install(&usb_config));
    int16_t *loaded = NULL;
    size_t loaded_frames = 0;
    char command[40];
    size_t used = 0;
    bool discard = false;
    for (;;) {
        uint8_t byte;
        if (usb_serial_jtag_read_bytes(&byte, 1, portMAX_DELAY) != 1) continue;
        // LOAD switches to binary after LF, including when the header ends in CRLF.
        if (byte == '\r' && used >= 4 && memcmp(command, "LOAD", 4) == 0) continue;
        if (byte != '\n' && byte != '\r') {
            if (byte != 0 && used < sizeof(command) - 1) command[used++] = byte;
            else discard = true;
            continue;
        }
        command[used] = '\0';
        if (discard) {
            send_line("\nTAB5 ERR COMMAND\n");
        } else if (used == 0) {
            continue;
        } else if (audio != ESP_OK) {
            send_line("\nTAB5 ERR SPEAKER_INIT\n");
        } else if (strncmp(command, "LOAD ", 5) == 0) {
            free(loaded);
            loaded = NULL;
            loaded_frames = load_pcm(command + 5, &loaded);
        } else if (strcmp(command, "REC") == 0 || strcmp(command, "PLAY") == 0) {
            bool record = strcmp(command, "REC") == 0;
            if (!loaded) {
                send_line("\nTAB5 ERR NO_SOURCE\n");
            } else if (record && !mic_ready) {
                send_line("\nTAB5 ERR MIC_INIT\n");
            } else {
                play_pcm(tx, record ? rx : NULL, loaded, loaded_frames);
            }
            free(loaded);
            loaded = NULL;
            loaded_frames = 0;
        } else {
            send_line("\nTAB5 ERR COMMAND\n");
        }
        used = 0;
        discard = false;
    }
}
