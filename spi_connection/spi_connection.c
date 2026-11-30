
#include <stdint.h>
#include <stdio.h>

#include "hardware/spi.h"
#include "pico/stdlib.h"

#define SPI_PORT spi0
#define PIN_MISO 16
#define PIN_CS   17
#define PIN_SCK  18
#define PIN_MOSI 19

int main(void)
{
    stdio_init_all();

    spi_init(SPI_PORT, 500000);
    spi_set_slave(SPI_PORT, true);

    spi_set_format(
        SPI_PORT,
        8,
        SPI_CPOL_0,
        SPI_CPHA_0,
        SPI_MSB_FIRST
    );

    gpio_set_function(PIN_MISO, GPIO_FUNC_SPI);
    gpio_set_function(PIN_MOSI, GPIO_FUNC_SPI);
    gpio_set_function(PIN_SCK, GPIO_FUNC_SPI);
    gpio_set_function(PIN_CS, GPIO_FUNC_SPI);

    sleep_ms(2000);

    printf("SPI receiver ready\r\n");

    while (1)
    {
        uint8_t rx_buffer[12] = {0};

        spi_read_blocking(SPI_PORT, 0, rx_buffer, 12);

        printf("DATA: ");

        for (int i = 0; i < 12; i++)
        {
            printf("%02X ", rx_buffer[i]);
        }

        printf("\r\n");
        sleep_ms(100);
    }
}
