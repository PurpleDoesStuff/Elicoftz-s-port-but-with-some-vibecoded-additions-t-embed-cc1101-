#include "lora_port.h"

#include <furi.h>
#include <furi_hal_gpio.h>
#include <furi_hal_power.h>
#include <furi_hal_resources.h>
#include <furi_hal_spi.h>
#include <furi_hal_spi_bus.h>

#include <driver/gpio.h>
#include <driver/i2c.h>
#include <esp_rom_sys.h>

#include <stdlib.h>
#include <string.h>

#include BOARD_INCLUDE

#define LORA_SPI_HZ (2 * 1000 * 1000)

struct LoraPort {
    LoraRadio radio;
    uint8_t pins[LoraPinCount];
    bool shared_spi;
    bool i2c_suspended;
    bool lock_board_bus;
    GpioPin nss;
    FuriHalSpiBusHandle spi;
};

static bool wired(const LoraPort* port, LoraPinRole role) {
    return port->pins[role] != LORA_PIN_NONE;
}

static void pin_write(const LoraPort* port, LoraPinRole role, bool level) {
    gpio_set_level((gpio_num_t)port->pins[role], level);
}

static bool pin_read(const LoraPort* port, LoraPinRole role) {
    return gpio_get_level((gpio_num_t)port->pins[role]) != 0;
}

/* The level is set before the driver is enabled to avoid a glitch. */
static void pin_output(const LoraPort* port, LoraPinRole role, bool level) {
    const gpio_num_t gpio = (gpio_num_t)port->pins[role];
    gpio_reset_pin(gpio);
    gpio_set_level(gpio, level);
    gpio_set_direction(gpio, GPIO_MODE_OUTPUT);
}

static void pin_input(const LoraPort* port, LoraPinRole role, gpio_pull_mode_t pull) {
    const gpio_num_t gpio = (gpio_num_t)port->pins[role];
    gpio_reset_pin(gpio);
    gpio_set_direction(gpio, GPIO_MODE_INPUT);
    gpio_set_pull_mode(gpio, pull);
}

/* ---- I2C hand-over ---- */

/* IO8/IO18 also carry the fuel gauge and charger. Their driver is removed
 * while the radio owns the pins, so battery readings pause meanwhile. */
static bool uses_i2c_pins(const LoraPort* port) {
    for(size_t i = 0; i < LoraPinCount; i++) {
        if(port->pins[i] == BOARD_PIN_QWIIC_SDA || port->pins[i] == BOARD_PIN_QWIIC_SCL) {
            return true;
        }
    }
    return false;
}

static void i2c_suspend(LoraPort* port) {
    if(!uses_i2c_pins(port)) return;
    i2c_driver_delete(I2C_NUM_0);
    port->i2c_suspended = true;
}

/* Same configuration as furi_hal_power_init(). */
static void i2c_resume(LoraPort* port) {
    if(!port->i2c_suspended) return;
    const i2c_config_t conf = {
        .mode = I2C_MODE_MASTER,
        .sda_io_num = BOARD_PIN_QWIIC_SDA,
        .scl_io_num = BOARD_PIN_QWIIC_SCL,
        .sda_pullup_en = GPIO_PULLUP_ENABLE,
        .scl_pullup_en = GPIO_PULLUP_ENABLE,
        .master.clk_speed = 100000,
    };
    i2c_param_config(I2C_NUM_0, &conf);
    i2c_driver_install(I2C_NUM_0, I2C_MODE_MASTER, 0, 0, 0);
    port->i2c_suspended = false;
}

/* ---- Onboard nRF24 (T-Embed Plus) ---- */

/* IO44/IO43 are also the nRF24's CSN/CE. If IO44 carries a LoRa signal the
 * nRF24 can get selected mid-transfer, so the board SPI bus is held idle then.
 * Both lines go back to their boot levels on release. */
static bool uses_pin(const LoraPort* port, uint8_t gpio) {
    for(size_t i = 0; i < LoraPinCount; i++) {
        if(port->pins[i] == gpio) return true;
    }
    return false;
}

static void nrf24_restore(const LoraPort* port) {
#ifdef BOARD_PIN_NRF24_CSN
    if(uses_pin(port, BOARD_PIN_NRF24_CSN)) {
        gpio_set_level((gpio_num_t)BOARD_PIN_NRF24_CSN, 1);
        gpio_set_direction((gpio_num_t)BOARD_PIN_NRF24_CSN, GPIO_MODE_OUTPUT);
    }
#endif
#ifdef BOARD_PIN_NRF24_CE
    if(uses_pin(port, BOARD_PIN_NRF24_CE)) {
        gpio_set_level((gpio_num_t)BOARD_PIN_NRF24_CE, 0);
        gpio_set_direction((gpio_num_t)BOARD_PIN_NRF24_CE, GPIO_MODE_OUTPUT);
    }
#endif
}

/* ---- HAL callbacks ---- */

/* SPI mode 0, MSB first. MOSI only ever changes while SCK is low. */
static void software_transfer(LoraPort* port, const uint8_t* tx, uint8_t* rx, size_t size) {
    pin_write(port, LoraPinNss, false);
    esp_rom_delay_us(2);
    for(size_t i = 0; i < size; i++) {
        uint8_t out = tx[i];
        uint8_t in = 0;
        for(uint8_t bit = 0; bit < 8; bit++) {
            pin_write(port, LoraPinMosi, out & 0x80);
            esp_rom_delay_us(2);
            pin_write(port, LoraPinSck, true);
            esp_rom_delay_us(2);
            in = (in << 1) | pin_read(port, LoraPinMiso);
            pin_write(port, LoraPinSck, false);
            out <<= 1;
        }
        if(rx) rx[i] = in;
    }
    esp_rom_delay_us(2);
    pin_write(port, LoraPinNss, true);
    esp_rom_delay_us(2);
}

static void port_transfer(void* context, const uint8_t* tx, uint8_t* rx, size_t size) {
    LoraPort* port = context;
    if(port->shared_spi) {
        /* Acquiring also locks out the display and SD card. */
        furi_hal_spi_acquire(&port->spi);
        furi_hal_spi_bus_trx(&port->spi, tx, rx, size, 100);
        furi_hal_spi_release(&port->spi);
    } else {
        if(port->lock_board_bus) furi_hal_spi_bus_lock();
        software_transfer(port, tx, rx, size);
        if(port->lock_board_bus) furi_hal_spi_bus_unlock();
    }
}

static void port_set_reset(void* context, bool level) {
    pin_write(context, LoraPinRst, level);
}

static bool port_get_busy(void* context) {
    return pin_read(context, LoraPinBusy);
}

static void port_set_rf_switch(void* context, bool rx, bool tx) {
    LoraPort* port = context;
    if(wired(port, LoraPinRxen)) pin_write(port, LoraPinRxen, rx);
    if(wired(port, LoraPinTxen)) pin_write(port, LoraPinTxen, tx);
}

static void port_delay_ms(void* context, uint32_t ms) {
    UNUSED(context);
    furi_delay_ms(ms);
}

/* ---- Open / close ---- */

static void port_claim_pins(LoraPort* port) {
    i2c_suspend(port);
#ifdef BOARD_PIN_NRF24_CSN
    port->lock_board_bus = !port->shared_spi && uses_pin(port, BOARD_PIN_NRF24_CSN);
#endif

    if(port->shared_spi) {
        port->nss = (GpioPin){.port = NULL, .pin = port->pins[LoraPinNss]};
        port->spi = (FuriHalSpiBusHandle){
            .bus = &furi_hal_spi_bus_subghz,
            .miso = &gpio_ext_pa6,
            .mosi = &gpio_ext_pa7,
            .sck = &gpio_ext_pb3,
            .cs = &port->nss,
            .frequency_hz = LORA_SPI_HZ,
            .mode = 0,
        };
        gpio_reset_pin((gpio_num_t)port->pins[LoraPinNss]);
        furi_hal_spi_bus_handle_init(&port->spi);
    } else {
        /* SCK first: it must be low before MOSI moves. */
        pin_output(port, LoraPinSck, false);
        pin_output(port, LoraPinNss, true);
        pin_output(port, LoraPinMosi, false);
        pin_input(port, LoraPinMiso, GPIO_PULLUP_ONLY);
    }

    if(wired(port, LoraPinRst)) pin_output(port, LoraPinRst, true);
    if(wired(port, LoraPinBusy)) pin_input(port, LoraPinBusy, GPIO_PULLDOWN_ONLY);
    if(wired(port, LoraPinRxen)) pin_output(port, LoraPinRxen, false);
    if(wired(port, LoraPinTxen)) pin_output(port, LoraPinTxen, false);
}

static void port_release_pins(LoraPort* port) {
    if(port->shared_spi) {
        furi_hal_spi_bus_handle_deinit(&port->spi);
        gpio_reset_pin((gpio_num_t)port->pins[LoraPinNss]);
    } else {
        /* Release MOSI while SCK is still low, then SCK. */
        gpio_reset_pin((gpio_num_t)port->pins[LoraPinMosi]);
        gpio_reset_pin((gpio_num_t)port->pins[LoraPinSck]);
        gpio_reset_pin((gpio_num_t)port->pins[LoraPinNss]);
        gpio_reset_pin((gpio_num_t)port->pins[LoraPinMiso]);
    }
    for(size_t i = LoraPinRst; i < LoraPinCount; i++) {
        if(port->pins[i] != LORA_PIN_NONE) gpio_reset_pin((gpio_num_t)port->pins[i]);
    }
    nrf24_restore(port);
    i2c_resume(port);
}

LoraPort* lora_port_open(const LoraSettings* settings, const char** error) {
    const char* pin_error = lora_settings_check_pins(settings);
    if(pin_error) {
        *error = pin_error;
        return NULL;
    }

    LoraPort* port = malloc(sizeof(LoraPort));
    memset(port, 0, sizeof(LoraPort));
    memcpy(port->pins, settings->pins, sizeof(port->pins));
    port->shared_spi = lora_settings_uses_shared_spi(settings);

    furi_hal_power_insomnia_enter();
    port_claim_pins(port);

    const LoraHal hal = {
        .ctx = port,
        .transfer = port_transfer,
        .set_reset = wired(port, LoraPinRst) ? port_set_reset : NULL,
        .get_busy = wired(port, LoraPinBusy) ? port_get_busy : NULL,
        .set_rf_switch = (wired(port, LoraPinRxen) || wired(port, LoraPinTxen)) ?
                             port_set_rf_switch :
                             NULL,
        .delay_ms = port_delay_ms,
    };

    if(!lora_radio_init(&port->radio, &hal, (LoraChip)settings->chip)) {
        *error = "No module found\nCheck wiring and power";
    } else if(!lora_radio_configure(&port->radio, &settings->radio)) {
        *error = "Module setup failed\nCheck BUSY and settings";
    } else {
        return port;
    }

    lora_port_close(port);
    return NULL;
}

void lora_port_close(LoraPort* port) {
    if(!port) return;
    lora_radio_sleep(&port->radio);
    port_release_pins(port);
    furi_hal_power_insomnia_exit();
    free(port);
}

LoraRadio* lora_port_radio(LoraPort* port) {
    return &port->radio;
}
