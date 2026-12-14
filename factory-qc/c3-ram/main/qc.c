#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include "driver/i2c_master.h"
#include "driver/spi_slave.h"
#include "driver/uart.h"
#include "esp_adc/adc_cali_scheme.h"
#include "esp_adc/adc_oneshot.h"
#include "freertos/FreeRTOS.h"
#include "freertos/event_groups.h"
#include "freertos/task.h"

static i2c_master_dev_handle_t charger;
static adc_oneshot_unit_handle_t adc;
static adc_cali_handle_t calibration;
static int spi_ready;
static EventGroupHandle_t park_events;
enum { PARK_REQUESTED = 1, UART_PARKED = 2 };

static void spi_task(void *unused)
{
    uint8_t tx[16] = {0}, rx[16];
    for (;;) {
        spi_slave_transaction_t x = {
            .length = sizeof(rx) * 8,
            .rx_buffer = rx, .tx_buffer = tx,
        };
        if (spi_slave_transmit(SPI2_HOST, &x, portMAX_DELAY) != ESP_OK) break;
        memset(tx, 0, sizeof(tx));
        if (x.trans_len != sizeof(rx) * 8) continue;
        if (memcmp(rx, "QCI1", 4) == 0) {
            memcpy(tx, "QCT1", 4);
        } else if (memcmp(rx, "QCE1", 4) == 0) {
            /* ACK only after the last ADC/I²C/UART measurement has finished. */
            xEventGroupSetBits(park_events, PARK_REQUESTED);
            xEventGroupWaitBits(park_events, UART_PARKED, pdFALSE, pdTRUE, portMAX_DELAY);
            memcpy(tx, "QCA1", 4);
        } else if (!(xEventGroupGetBits(park_events) & PARK_REQUESTED) &&
                   memcmp(rx, "QCS1", 4) == 0) {
            memcpy(tx, "QCR1", 4);
        } else continue;
        memcpy(tx + 4, rx + 4, 12);
    }
    spi_ready = 0;
    vTaskDelete(NULL);
}

static void init_spi(void)
{
    spi_bus_config_t bus = {
        /* R0.5 routes SCLK/CS to USB D+/D-. GPIO4/5 are rail enables. */
        .mosi_io_num = 6, .miso_io_num = 7, .sclk_io_num = 19,
        .quadwp_io_num = -1, .quadhd_io_num = -1,
        .max_transfer_sz = 16,
    };
    spi_slave_interface_config_t slave = {
        .spics_io_num = 18, .queue_size = 1, .mode = 0,
    };
    if (spi_slave_initialize(SPI2_HOST, &bus, &slave, SPI_DMA_DISABLED) == ESP_OK)
        spi_ready = xTaskCreate(spi_task, "qc-spi", 2048, NULL, 8, NULL) == pdPASS;
}

static void init_measurements(void)
{
    i2c_master_bus_handle_t bus;
    i2c_master_bus_config_t config = {
        .i2c_port = I2C_NUM_0, .scl_io_num = 8, .sda_io_num = 9,
        .clk_source = I2C_CLK_SRC_DEFAULT, .glitch_ignore_cnt = 7,
        .flags.enable_internal_pullup = 1,
    };
    i2c_device_config_t dev = {
        .dev_addr_length = I2C_ADDR_BIT_LEN_7, .device_address = 0x6b, .scl_speed_hz = 100000,
    };
    if (i2c_new_master_bus(&config, &bus) == ESP_OK)
        i2c_master_bus_add_device(bus, &dev, &charger);

    adc_oneshot_unit_init_cfg_t unit = {.unit_id = ADC_UNIT_1};
    adc_oneshot_chan_cfg_t channel = {.bitwidth = ADC_BITWIDTH_12, .atten = ADC_ATTEN_DB_2_5};
    adc_cali_curve_fitting_config_t cal = {
        .unit_id = ADC_UNIT_1, .chan = ADC_CHANNEL_1,
        .atten = ADC_ATTEN_DB_2_5, .bitwidth = ADC_BITWIDTH_12,
    };
    if (adc_oneshot_new_unit(&unit, &adc) == ESP_OK &&
        adc_oneshot_config_channel(adc, ADC_CHANNEL_1, &channel) == ESP_OK)
        adc_cali_create_scheme_curve_fitting(&cal, &calibration);
}

static int read_reg(uint8_t reg)
{
    uint8_t value;
    if (!charger || i2c_master_transmit_receive(charger, &reg, 1, &value, 1, 50) != ESP_OK)
        return -1;
    return value;
}

static void reply(const char *nonce)
{
    int raw = -1, mv = -1, sum = 0;
    for (unsigned i = 0; adc && i < 16; i++) {
        int sample;
        if (adc_oneshot_read(adc, ADC_CHANNEL_1, &sample) != ESP_OK) break;
        sum += sample;
        if (i == 15) raw = sum / 16;
    }
    int pin_mv;
    if (raw >= 0 && calibration && adc_cali_raw_to_voltage(calibration, raw, &pin_mv) == ESP_OK)
        mv = pin_mv * 651 / 151;
    /* REG09 is read-to-clear. Only use the part and live status registers. */
    int part = read_reg(0x0b), status = read_reg(0x08);
    char out[144];
    int n = snprintf(out, sizeof(out), "EPCQ1 %s spi=%d part=%d status=%d raw=%d mv=%d\n",
                     nonce, spi_ready, part, status, raw, mv);
    uart_write_bytes(UART_NUM_0, out, n);
}

void app_main(void)
{
    uart_config_t config = {
        .baud_rate = 115200, .data_bits = UART_DATA_8_BITS, .parity = UART_PARITY_DISABLE,
        .stop_bits = UART_STOP_BITS_1, .flow_ctrl = UART_HW_FLOWCTRL_DISABLE,
        .source_clk = UART_SCLK_DEFAULT,
    };
    if (uart_param_config(UART_NUM_0, &config) != ESP_OK ||
        uart_set_pin(UART_NUM_0, 21, 20, UART_PIN_NO_CHANGE, UART_PIN_NO_CHANGE) != ESP_OK ||
        uart_driver_install(UART_NUM_0, 256, 0, 0, NULL, 0) != ESP_OK) return;
    park_events = xEventGroupCreate();
    if (!park_events) return;
    init_spi();
    init_measurements();
    char line[32];
    unsigned used = 0;
    while (!(xEventGroupGetBits(park_events) & PARK_REQUESTED)) {
        uint8_t c;
        if (uart_read_bytes(UART_NUM_0, &c, 1, pdMS_TO_TICKS(40) + 1) != 1) continue;
        if (c == '\n') {
            line[used] = 0;
            if (used == 22 && memcmp(line, "PROBE ", 6) == 0 &&
                strspn(line + 6, "0123456789abcdef") == 16)
                reply(line + 6);
            used = 0;
        } else if (c >= ' ' && c <= '~' && used < sizeof(line) - 1) {
            line[used++] = c;
        } else used = 0;
    }
    uart_wait_tx_done(UART_NUM_0, pdMS_TO_TICKS(100));
    uart_driver_delete(UART_NUM_0);
    xEventGroupSetBits(park_events, UART_PARKED);
}
