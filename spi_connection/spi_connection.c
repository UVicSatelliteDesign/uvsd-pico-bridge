#include <stdio.h>
#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#include "pico/stdlib.h"
#include "pico/stdio_usb.h"
#include "hardware/spi.h"

#define SPI_PORT spi0
#define PIN_MISO 16
#define PIN_CS 17
#define PIN_SCK 18
#define PIN_MOSI 19

#define XFER_LEN 512 // must equal FRAME_XFER_LEN on the nRF
#define SPI_HZ (1 * 1000 * 1000)
#define MAX_FRAME 131072 // worst case RLE frame is about 128010 bytes with framing

static uint8_t frame_buf[MAX_FRAME];
static uint8_t chunk[XFER_LEN];
static int chunk_pos = XFER_LEN; // start empty so the first call refills

static inline uint8_t slave_read_byte(void)
{
    // Wait until the nRF master clocks in a byte into the RX FIFO
    while (!spi_is_readable(SPI_PORT))
    {
        tight_loop_contents();
    }
    return (uint8_t)(spi_get_hw(SPI_PORT)->dr);
}


static uint8_t next_byte(void)
{
    if (chunk_pos >= XFER_LEN)
    {
        // refill the chunk
        spi_read_blocking(SPI_PORT, 0, chunk, XFER_LEN);
        chunk_pos = 0;
    }
    return chunk[chunk_pos++];
}

static void resync_hello(void)
{
    uint8_t b;
    // discard anything already sitting in the FIFO
    while (spi_is_readable(SPI_PORT))
        (void)spi_get_hw(SPI_PORT)->dr;

    // consume bytes until we see the start of the message
    do
    {
        spi_read_blocking(SPI_PORT, 0, &b, 1);
    } while (b != 'H');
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
// non-blocking, like spi_getc
static bool pico_spi_getc(uint8_t *out)
{
    if (!spi_is_readable(SPI_PORT))
        return false;
    *out = (uint8_t)spi_get_hw(SPI_PORT)->dr;
    return true;
}

// Reads one packet into frame_buf: AA 55 | TYPE | LEN(4 LE) | PAYLOAD | CRC(2 LE)
// Returns the total packet length, or 0 on a bad length or CRC.
static size_t spi_receive_frame(void)
{

  

    // uint8_t buf[12];
    // spi_read_blocking(SPI_PORT, 0, buf, sizeof(buf));
    // printf("rx: ");
    // for (int i = 0; i < 12; i++)
    //     printf("%02X ", buf[i]);
    // // sleep_ms(200);
    // printf("\n");

    // return 0; // nothing to forward yet
    // // 1. hunt for sync (can straddle chunk boundaries, next_byte handles that)
   uint8_t prev = 0, b = 0;

    // 1. Hunt for sync words (0xAA followed by 0x55)
    while (true)
    {
        b = slave_read_byte();
        printf("spi_receive_frame: got byte %02X\n", b);
        if (prev == 0xAA && b == 0x55)
            break;
        prev = b;
    }

    frame_buf[0] = 0xAA;
    frame_buf[1] = 0x55;

    // 2. Read type (1 byte) + payload length (4 bytes LE)
    for (int i = 2; i < 7; i++)
    {
        frame_buf[i] = slave_read_byte();
    }

    uint32_t len = (uint32_t)frame_buf[3] |
                   ((uint32_t)frame_buf[4] << 8) |
                   ((uint32_t)frame_buf[5] << 16) |
                   ((uint32_t)frame_buf[6] << 24);

    if (len > MAX_FRAME - 9)
    {
        return 0; // Invalid length or desync
    }

    // 3. Read payload + 2-byte CRC
    size_t total = 7 + (size_t)len + 2;
    for (size_t i = 7; i < total; i++)
    {
        frame_buf[i] = slave_read_byte();
    }

    // 4. Verify CRC (covers TYPE + LENGTH + PAYLOAD)
    uint16_t rx_crc = (uint16_t)frame_buf[total - 2] | ((uint16_t)frame_buf[total - 1] << 8);
    if (crc16(&frame_buf[2], 5 + (size_t)len) != rx_crc)
    {
        return 0; // Checksum mismatch
    }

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
    printf("Frame sent via USB %lu bytes and data: ", (unsigned long)length);
    for (size_t i = 0; i < length; i++)
    {
        printf("%02X ", data[i]);
    }
    printf("\n");
    stdio_flush();
}
int main(void)
{
  stdio_init_all();
    stdio_set_translate_crlf(&stdio_usb, false);

    spi_init(SPI_PORT, SPI_HZ);

    // Ensure this mode matches your nRF setting!
    // If nRF uses MODE_0: CPOL=0, CPHA=0
    // If nRF uses MODE_1: CPOL=0, CPHA=1
    spi_set_format(SPI_PORT, 8, SPI_CPOL_0, SPI_CPHA_1, SPI_MSB_FIRST);

    spi_set_slave(SPI_PORT, true);

    gpio_set_function(PIN_MISO, GPIO_FUNC_SPI);
    gpio_set_function(PIN_SCK,  GPIO_FUNC_SPI);
    gpio_set_function(PIN_MOSI, GPIO_FUNC_SPI);
    gpio_set_function(PIN_CS,   GPIO_FUNC_SPI);

    // Optional: Add weak pull-up on CS and pull-down on SCK to avoid floating edges

    printf("SPI to USB bridge starting\n");
    // resync_hello();
    // uint8_t buf[12];
    // buf[0] = 'H';
    // spi_read_blocking(SPI_PORT, 0, &buf[1], 11);
    while (true)
    {
        size_t len = spi_receive_frame();
        printf("spi_receive_frame returned %lu\n", (unsigned long)len);
        if (len)
        {

            printf("Frame received via SPI %lu bytes and data: ", (unsigned long)len);
            for (size_t i = 0; i < len; i++)
            {
                printf("%02X ", frame_buf[i]);
            }
            printf("\n");
            send_frame_usb(frame_buf, len);
        }
        // on a bad CRC or length we just loop and hunt for the next sync
    }
}