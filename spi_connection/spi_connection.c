#include <stdio.h>
#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#include "pico/stdlib.h"
#include "pico/stdio_usb.h"
#include "hardware/spi.h"

#define SPI_PORT spi0
#define PIN_MISO 16
#define PIN_CS   17
#define PIN_SCK  18
#define PIN_MOSI 19
#define PIN_DR   20

#define XFER_LEN  512                 // must equal FRAME_XFER_LEN on the nRF
#define SPI_HZ    (1 * 1000 * 1000)   // raise to 4 MHz once the wiring is solid
#define MAX_FRAME 131072              // worst case RLE frame is about 128010 bytes with framing

static uint8_t frame_buf[MAX_FRAME];
static uint8_t chunk[XFER_LEN];
static int chunk_pos = XFER_LEN;      // start empty so the first call refills

static void cs_select(void)
{
    gpio_put(PIN_CS, 0);
    sleep_us(10);
}

static void cs_deselect(void)
{
    sleep_us(10);
    gpio_put(PIN_CS, 1);
}

// Pull one 512 byte block from the nRF. Only clocks when DR is high.
static void refill_chunk(void)
{
    static const uint8_t zeros[XFER_LEN] = {0};

    // wait until the nRF has armed a block
    while (!gpio_get(PIN_DR))
        tight_loop_contents();

    cs_select();
    spi_write_read_blocking(SPI_PORT, zeros, chunk, XFER_LEN);
    cs_deselect();

    // The nRF drops DR from its END interrupt. Wait for that so a stale
    // high from this transfer is not mistaken for the next block.
    absolute_time_t deadline = make_timeout_time_us(2000);
    while (gpio_get(PIN_DR) && !time_reached(deadline))
        tight_loop_contents();

    chunk_pos = 0;
}

static uint8_t next_byte(void)
{
    if (chunk_pos >= XFER_LEN)
        refill_chunk();
    return chunk[chunk_pos++];
}

static uint16_t crc16(const uint8_t *d, size_t n)
{
    uint16_t crc = 0xFFFF;
    while (n--)
    {
        crc ^= (uint16_t)(*d++) << 8;
        for (int i = 0; i < 8; i++)
            crc = (crc & 0x8000) ? (uint16_t)((crc << 1) ^ 0x1021) : (uint16_t)(crc << 1);
    }
    return crc;
}

// Reads one packet into frame_buf: AA 55 | TYPE | LEN(4 LE) | PAYLOAD | CRC(2 LE)
// Returns the total packet length, or 0 on a bad length or CRC.
static size_t spi_receive_frame(void)
{
    // 1. hunt for sync (can straddle chunk boundaries, next_byte handles that)
    uint8_t prev = 0, b;
    while (true)
    {
        b = next_byte();
        if (prev == 0xAA && b == 0x55)
            break;
        prev = b;
    }
    frame_buf[0] = 0xAA;
    frame_buf[1] = 0x55;

    // 2. type + 4 byte little endian length
    for (int i = 0; i < 5; i++)
        frame_buf[2 + i] = next_byte();

    uint32_t len = (uint32_t)frame_buf[3] |
                   ((uint32_t)frame_buf[4] << 8) |
                   ((uint32_t)frame_buf[5] << 16) |
                   ((uint32_t)frame_buf[6] << 24);

    if (len > MAX_FRAME - 9)
        return 0;

    // 3. payload + crc
    size_t total = 7 + (size_t)len + 2;
    for (size_t i = 7; i < total; i++)
        frame_buf[i] = next_byte();

    // 4. CRC covers TYPE + LENGTH + PAYLOAD (not the sync bytes)
    uint16_t rx_crc = (uint16_t)frame_buf[total - 2] | ((uint16_t)frame_buf[total - 1] << 8);
    if (crc16(&frame_buf[2], 5 + (size_t)len) != rx_crc)
        return 0;

    return total;
}

// Forward the packet to the host unchanged. No text, no markers.
static void send_frame_usb(const uint8_t *data, size_t length)
{
    size_t sent = 0;
    while (sent < length)
    {
        size_t n = length - sent;
        if (n > 4096)
            n = 4096;
        stdio_put_string((const char *)data + sent, (int)n, false, false);
        sent += n;
    }
    stdio_flush();
}

int main(void)
{
    stdio_init_all();
    stdio_set_translate_crlf(&stdio_usb, false);   // once, so 0x0A bytes are never expanded

    spi_init(SPI_PORT, SPI_HZ);
    spi_set_format(SPI_PORT, 8, SPI_CPOL_0, SPI_CPHA_0, SPI_MSB_FIRST);   // mode 0, matches nRF CONFIG = 0

    gpio_set_function(PIN_MISO, GPIO_FUNC_SPI);
    gpio_set_function(PIN_SCK,  GPIO_FUNC_SPI);
    gpio_set_function(PIN_MOSI, GPIO_FUNC_SPI);

    gpio_init(PIN_CS);
    gpio_set_dir(PIN_CS, GPIO_OUT);
    gpio_put(PIN_CS, 1);

    gpio_init(PIN_DR);
    gpio_set_dir(PIN_DR, GPIO_IN);
    gpio_pull_down(PIN_DR);

    while (!stdio_usb_connected())
        sleep_ms(100);

    while (true)
    {
        size_t len = spi_receive_frame();
        if (len)
            send_frame_usb(frame_buf, len);
        // on a bad CRC or length we just loop and hunt for the next sync
    }
}