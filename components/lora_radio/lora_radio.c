#include "lora_radio.h"

#include <string.h>

#define XTAL_HZ 32000000ULL

/* ---- SX126x opcodes and registers ---- */
#define SX126X_SET_SLEEP            0x84
#define SX126X_SET_STANDBY          0x80
#define SX126X_SET_TX               0x83
#define SX126X_SET_RX               0x82
#define SX126X_SET_PACKET_TYPE      0x8A
#define SX126X_SET_RF_FREQUENCY     0x86
#define SX126X_SET_PA_CONFIG        0x95
#define SX126X_SET_TX_PARAMS        0x8E
#define SX126X_SET_BUFFER_BASE      0x8F
#define SX126X_SET_MODULATION       0x8B
#define SX126X_SET_PACKET_PARAMS    0x8C
#define SX126X_SET_DIO_IRQ          0x08
#define SX126X_GET_IRQ_STATUS       0x12
#define SX126X_CLEAR_IRQ_STATUS     0x02
#define SX126X_SET_DIO2_RF_SWITCH   0x9D
#define SX126X_SET_DIO3_TCXO        0x97
#define SX126X_CALIBRATE            0x89
#define SX126X_CALIBRATE_IMAGE      0x98
#define SX126X_CLEAR_DEVICE_ERRORS  0x07
#define SX126X_WRITE_REGISTER       0x0D
#define SX126X_READ_REGISTER        0x1D
#define SX126X_WRITE_BUFFER         0x0E
#define SX126X_READ_BUFFER          0x1E
#define SX126X_GET_RX_BUFFER_STATUS 0x13
#define SX126X_GET_PACKET_STATUS    0x14

#define SX126X_REG_IQ_POLARITY   0x0736
#define SX126X_REG_SYNC_WORD     0x0740
#define SX126X_REG_TX_MODULATION 0x0889
#define SX126X_REG_TX_CLAMP      0x08D8
#define SX126X_REG_OCP           0x08E7

#define SX126X_IRQ_TX_DONE    (1U << 0)
#define SX126X_IRQ_RX_DONE    (1U << 1)
#define SX126X_IRQ_HEADER_ERR (1U << 5)
#define SX126X_IRQ_CRC_ERR    (1U << 6)

/* ---- SX127x registers ---- */
#define SX127X_REG_FIFO          0x00
#define SX127X_REG_OP_MODE       0x01
#define SX127X_REG_FRF_MSB       0x06
#define SX127X_REG_PA_CONFIG     0x09
#define SX127X_REG_OCP           0x0B
#define SX127X_REG_LNA           0x0C
#define SX127X_REG_FIFO_ADDR     0x0D
#define SX127X_REG_FIFO_TX_BASE  0x0E
#define SX127X_REG_FIFO_RX_BASE  0x0F
#define SX127X_REG_FIFO_CURRENT  0x10
#define SX127X_REG_IRQ_FLAGS     0x12
#define SX127X_REG_RX_BYTES      0x13
#define SX127X_REG_PKT_SNR       0x19
#define SX127X_REG_PKT_RSSI      0x1A
#define SX127X_REG_MODEM_CONFIG1 0x1D
#define SX127X_REG_MODEM_CONFIG2 0x1E
#define SX127X_REG_PREAMBLE_MSB  0x20
#define SX127X_REG_PAYLOAD_LEN   0x22
#define SX127X_REG_MAX_PAYLOAD   0x23
#define SX127X_REG_MODEM_CONFIG3 0x26
#define SX127X_REG_DETECT_OPT    0x31
#define SX127X_REG_DETECT_THRESH 0x37
#define SX127X_REG_SYNC_WORD     0x39
#define SX127X_REG_VERSION       0x42
#define SX127X_REG_PA_DAC        0x4D

#define SX127X_MODE_LORA     0x80
#define SX127X_MODE_LOW_FREQ 0x08
#define SX127X_MODE_SLEEP    0x00
#define SX127X_MODE_STANDBY  0x01
#define SX127X_MODE_TX       0x03
#define SX127X_MODE_RX_CONT  0x05

#define SX127X_IRQ_RX_DONE 0x40
#define SX127X_IRQ_CRC_ERR 0x20
#define SX127X_IRQ_TX_DONE 0x08

static const uint32_t bandwidth_hz[LoraBwCount] = {62500, 125000, 250000, 500000};

static void delay(LoraRadio* radio, uint32_t ms) {
    radio->hal.delay_ms(radio->hal.ctx, ms);
}

static void rf_switch(LoraRadio* radio, bool rx, bool tx) {
    if(radio->hal.set_rf_switch) radio->hal.set_rf_switch(radio->hal.ctx, rx, tx);
}

/* Low data rate optimisation is mandatory once a symbol lasts over 16 ms. */
static bool low_data_rate(const LoraConfig* config) {
    const uint32_t symbol_us =
        (uint32_t)((1000000ULL << config->spreading_factor) / bandwidth_hz[config->bandwidth]);
    return symbol_us > 16000;
}

/* ======================== SX126x ======================== */

static void sx126x_wait(LoraRadio* radio) {
    if(!radio->hal.get_busy) {
        delay(radio, 2);
        return;
    }
    for(uint32_t ms = 0; ms < 100; ms++) {
        if(!radio->hal.get_busy(radio->hal.ctx)) return;
        delay(radio, 1);
    }
    radio->busy_timeout = true;
}

static void sx126x_cmd(LoraRadio* radio, uint8_t opcode, const uint8_t* args, size_t size) {
    uint8_t tx[12] = {opcode};
    if(size) memcpy(&tx[1], args, size);
    if(radio->hal.get_busy) sx126x_wait(radio);
    radio->hal.transfer(radio->hal.ctx, tx, NULL, size + 1);
    sx126x_wait(radio);
}

/* Read command: opcode, then `size` bytes clocked out. out[0] is the byte
 * received together with the first NOP (the status byte). */
static void sx126x_get(LoraRadio* radio, uint8_t opcode, uint8_t* out, size_t size) {
    uint8_t tx[8] = {opcode};
    uint8_t rx[8] = {0};
    if(radio->hal.get_busy) sx126x_wait(radio);
    radio->hal.transfer(radio->hal.ctx, tx, rx, size + 1);
    memcpy(out, &rx[1], size);
}

static void sx126x_write_reg(LoraRadio* radio, uint16_t address, uint8_t value) {
    const uint8_t args[] = {address >> 8, address & 0xFF, value};
    sx126x_cmd(radio, SX126X_WRITE_REGISTER, args, sizeof(args));
}

static uint8_t sx126x_read_reg(LoraRadio* radio, uint16_t address) {
    const uint8_t tx[5] = {SX126X_READ_REGISTER, address >> 8, address & 0xFF, 0, 0};
    uint8_t rx[5] = {0};
    if(radio->hal.get_busy) sx126x_wait(radio);
    radio->hal.transfer(radio->hal.ctx, tx, rx, sizeof(tx));
    return rx[4];
}

static uint16_t sx126x_irq_status(LoraRadio* radio) {
    uint8_t out[3] = {0};
    sx126x_get(radio, SX126X_GET_IRQ_STATUS, out, sizeof(out));
    return (uint16_t)((out[1] << 8) | out[2]);
}

static void sx126x_clear_irq(LoraRadio* radio) {
    const uint8_t args[] = {0xFF, 0xFF};
    sx126x_cmd(radio, SX126X_CLEAR_IRQ_STATUS, args, sizeof(args));
}

static void sx126x_standby(LoraRadio* radio) {
    const uint8_t rc = 0;
    sx126x_cmd(radio, SX126X_SET_STANDBY, &rc, 1);
}

static bool sx126x_probe(LoraRadio* radio) {
    sx126x_standby(radio);
    const uint8_t patterns[] = {0xA5, 0x5A};
    for(size_t i = 0; i < sizeof(patterns); i++) {
        sx126x_write_reg(radio, SX126X_REG_SYNC_WORD, patterns[i]);
        if(sx126x_read_reg(radio, SX126X_REG_SYNC_WORD) != patterns[i]) return false;
    }
    return true;
}

static void sx126x_packet_params(LoraRadio* radio, uint8_t payload_size) {
    const LoraConfig* c = &radio->config;
    const uint8_t args[] = {
        c->preamble >> 8, c->preamble & 0xFF, 0x00 /* explicit header */,
        payload_size,     c->crc ? 1 : 0,     0x00 /* standard IQ */};
    sx126x_cmd(radio, SX126X_SET_PACKET_PARAMS, args, sizeof(args));
}

static void sx126x_calibrate_image(LoraRadio* radio, uint32_t hz) {
    uint8_t args[2];
    if(hz >= 902000000) {
        args[0] = 0xE1, args[1] = 0xE9;
    } else if(hz >= 863000000) {
        args[0] = 0xD7, args[1] = 0xDB;
    } else if(hz >= 779000000) {
        args[0] = 0xC1, args[1] = 0xC5;
    } else if(hz >= 470000000) {
        args[0] = 0x75, args[1] = 0x81;
    } else if(hz >= 430000000) {
        args[0] = 0x6B, args[1] = 0x6F;
    } else {
        return;
    }
    sx126x_cmd(radio, SX126X_CALIBRATE_IMAGE, args, sizeof(args));
    delay(radio, 5);
}

static void sx126x_configure(LoraRadio* radio) {
    const LoraConfig* c = &radio->config;
    static const uint8_t bandwidth_code[LoraBwCount] = {0x03, 0x04, 0x05, 0x06};

    sx126x_standby(radio);

    if(c->tcxo) {
        /* 0x000140 * 15.625 us = 5 ms start-up time */
        const uint8_t args[] = {c->tcxo - 1, 0x00, 0x01, 0x40};
        sx126x_cmd(radio, SX126X_SET_DIO3_TCXO, args, sizeof(args));
        const uint8_t clear[] = {0x00, 0x00};
        sx126x_cmd(radio, SX126X_CLEAR_DEVICE_ERRORS, clear, sizeof(clear));
        const uint8_t all = 0x7F;
        sx126x_cmd(radio, SX126X_CALIBRATE, &all, 1);
        delay(radio, 10);
    }

    const uint8_t dio2 = c->dio2_rf_switch ? 1 : 0;
    sx126x_cmd(radio, SX126X_SET_DIO2_RF_SWITCH, &dio2, 1);

    const uint8_t packet_type_lora = 0x01;
    sx126x_cmd(radio, SX126X_SET_PACKET_TYPE, &packet_type_lora, 1);

    sx126x_calibrate_image(radio, c->frequency_hz);
    const uint32_t frf = (uint32_t)(((uint64_t)c->frequency_hz << 25) / XTAL_HZ);
    const uint8_t freq[] = {frf >> 24, frf >> 16, frf >> 8, frf};
    sx126x_cmd(radio, SX126X_SET_RF_FREQUENCY, freq, sizeof(freq));

    /* SX1262 high-power PA, then limit set by SetTxParams */
    const uint8_t pa[] = {0x04, 0x07, 0x00, 0x01};
    sx126x_cmd(radio, SX126X_SET_PA_CONFIG, pa, sizeof(pa));
    sx126x_write_reg(radio, SX126X_REG_OCP, 0x38); /* 140 mA */
    /* Datasheet 15.2: better PA clamping into a mismatched antenna */
    sx126x_write_reg(
        radio, SX126X_REG_TX_CLAMP, sx126x_read_reg(radio, SX126X_REG_TX_CLAMP) | 0x1E);

    int8_t power = c->power_dbm;
    if(power > 22) power = 22;
    if(power < -9) power = -9;
    const uint8_t tx_params[] = {(uint8_t)power, 0x04 /* 200 us ramp */};
    sx126x_cmd(radio, SX126X_SET_TX_PARAMS, tx_params, sizeof(tx_params));

    const uint8_t base[] = {0x00, 0x00};
    sx126x_cmd(radio, SX126X_SET_BUFFER_BASE, base, sizeof(base));

    const uint8_t modulation[] = {
        c->spreading_factor,
        bandwidth_code[c->bandwidth],
        c->coding_rate - 4,
        low_data_rate(c) ? 1 : 0};
    sx126x_cmd(radio, SX126X_SET_MODULATION, modulation, sizeof(modulation));

    sx126x_packet_params(radio, LORA_MAX_PAYLOAD);

    /* Datasheet 15.1: modulation quality at 500 kHz */
    uint8_t tx_mod = sx126x_read_reg(radio, SX126X_REG_TX_MODULATION);
    tx_mod = (c->bandwidth == LoraBw500k) ? (tx_mod & ~0x04) : (tx_mod | 0x04);
    sx126x_write_reg(radio, SX126X_REG_TX_MODULATION, tx_mod);
    /* Datasheet 15.4: standard IQ */
    sx126x_write_reg(
        radio, SX126X_REG_IQ_POLARITY, sx126x_read_reg(radio, SX126X_REG_IQ_POLARITY) | 0x04);

    sx126x_write_reg(radio, SX126X_REG_SYNC_WORD, (c->sync_word & 0xF0) | 0x04);
    sx126x_write_reg(radio, SX126X_REG_SYNC_WORD + 1, ((c->sync_word & 0x0F) << 4) | 0x04);

    /* Latch IRQ flags so they can be polled; no DIO line is used. */
    const uint8_t irq[] = {0x02, 0x63, 0, 0, 0, 0, 0, 0};
    sx126x_cmd(radio, SX126X_SET_DIO_IRQ, irq, sizeof(irq));
    sx126x_clear_irq(radio);
}

static void sx126x_tx_start(LoraRadio* radio, const uint8_t* data, size_t size) {
    sx126x_standby(radio);
    sx126x_packet_params(radio, size);

    uint8_t tx[LORA_MAX_PAYLOAD + 2] = {SX126X_WRITE_BUFFER, 0x00};
    memcpy(&tx[2], data, size);
    if(radio->hal.get_busy) sx126x_wait(radio);
    radio->hal.transfer(radio->hal.ctx, tx, NULL, size + 2);
    sx126x_wait(radio);

    sx126x_clear_irq(radio);
    rf_switch(radio, false, true);
    const uint8_t no_timeout[] = {0, 0, 0};
    sx126x_cmd(radio, SX126X_SET_TX, no_timeout, sizeof(no_timeout));
}

static void sx126x_rx_start(LoraRadio* radio) {
    sx126x_standby(radio);
    sx126x_packet_params(radio, LORA_MAX_PAYLOAD);
    sx126x_clear_irq(radio);
    rf_switch(radio, true, false);
    const uint8_t continuous[] = {0xFF, 0xFF, 0xFF};
    sx126x_cmd(radio, SX126X_SET_RX, continuous, sizeof(continuous));
}

static LoraRxResult sx126x_rx_poll(LoraRadio* radio, LoraPacket* packet) {
    const uint16_t irq = sx126x_irq_status(radio);
    if(!(irq & (SX126X_IRQ_RX_DONE | SX126X_IRQ_HEADER_ERR))) return LoraRxNone;
    sx126x_clear_irq(radio);
    /* All ones means nothing is driving MISO, not a received packet. */
    if(irq == 0xFFFF) return LoraRxNone;
    if(irq & (SX126X_IRQ_CRC_ERR | SX126X_IRQ_HEADER_ERR)) return LoraRxError;

    uint8_t buffer_status[3] = {0}; /* status, length, start offset */
    sx126x_get(radio, SX126X_GET_RX_BUFFER_STATUS, buffer_status, sizeof(buffer_status));
    packet->size = buffer_status[1];

    uint8_t tx[LORA_MAX_PAYLOAD + 3] = {SX126X_READ_BUFFER, buffer_status[2], 0};
    uint8_t rx[LORA_MAX_PAYLOAD + 3] = {0};
    if(radio->hal.get_busy) sx126x_wait(radio);
    radio->hal.transfer(radio->hal.ctx, tx, rx, (size_t)packet->size + 3);
    memcpy(packet->data, &rx[3], packet->size);

    uint8_t status[4] = {0}; /* status, rssi, snr, signal rssi */
    sx126x_get(radio, SX126X_GET_PACKET_STATUS, status, sizeof(status));
    packet->rssi_dbm = -(int16_t)(status[1] / 2);
    packet->snr_db = (int8_t)status[2] / 4;
    return LoraRxPacket;
}

/* ======================== SX127x ======================== */

static uint8_t sx127x_read(LoraRadio* radio, uint8_t reg) {
    const uint8_t tx[2] = {reg & 0x7F, 0};
    uint8_t rx[2] = {0};
    radio->hal.transfer(radio->hal.ctx, tx, rx, sizeof(tx));
    return rx[1];
}

static void sx127x_write(LoraRadio* radio, uint8_t reg, uint8_t value) {
    const uint8_t tx[2] = {reg | 0x80, value};
    radio->hal.transfer(radio->hal.ctx, tx, NULL, sizeof(tx));
}

static void sx127x_mode(LoraRadio* radio, uint8_t mode) {
    if(radio->config.frequency_hz && radio->config.frequency_hz < 525000000) {
        mode |= SX127X_MODE_LOW_FREQ;
    }
    sx127x_write(radio, SX127X_REG_OP_MODE, SX127X_MODE_LORA | mode);
}

static bool sx127x_probe(LoraRadio* radio) {
    return sx127x_read(radio, SX127X_REG_VERSION) == 0x12;
}

static void sx127x_configure(LoraRadio* radio) {
    const LoraConfig* c = &radio->config;
    static const uint8_t bandwidth_code[LoraBwCount] = {6, 7, 8, 9};

    /* The LoRa bit can only be changed while asleep. */
    sx127x_write(radio, SX127X_REG_OP_MODE, SX127X_MODE_SLEEP);
    delay(radio, 2);
    sx127x_mode(radio, SX127X_MODE_SLEEP);
    delay(radio, 2);
    sx127x_mode(radio, SX127X_MODE_STANDBY);

    const uint32_t frf = (uint32_t)(((uint64_t)c->frequency_hz << 19) / XTAL_HZ);
    sx127x_write(radio, SX127X_REG_FRF_MSB, frf >> 16);
    sx127x_write(radio, SX127X_REG_FRF_MSB + 1, frf >> 8);
    sx127x_write(radio, SX127X_REG_FRF_MSB + 2, frf);

    /* RFM95 style modules wire the antenna to PA_BOOST. */
    int8_t power = c->power_dbm;
    if(power < 2) power = 2;
    if(power > 20) power = 20;
    if(power > 17) {
        sx127x_write(radio, SX127X_REG_PA_DAC, 0x87); /* +20 dBm mode */
        sx127x_write(radio, SX127X_REG_PA_CONFIG, 0x80 | (power - 5));
        sx127x_write(radio, SX127X_REG_OCP, 0x31); /* 140 mA */
    } else {
        sx127x_write(radio, SX127X_REG_PA_DAC, 0x84);
        sx127x_write(radio, SX127X_REG_PA_CONFIG, 0x80 | (power - 2));
        sx127x_write(radio, SX127X_REG_OCP, 0x2B); /* 100 mA */
    }

    sx127x_write(radio, SX127X_REG_LNA, 0x23);
    sx127x_write(
        radio,
        SX127X_REG_MODEM_CONFIG1,
        (bandwidth_code[c->bandwidth] << 4) | ((c->coding_rate - 4) << 1));
    sx127x_write(
        radio, SX127X_REG_MODEM_CONFIG2, (c->spreading_factor << 4) | (c->crc ? 0x04 : 0));
    sx127x_write(radio, SX127X_REG_MODEM_CONFIG3, (low_data_rate(c) ? 0x08 : 0) | 0x04);
    sx127x_write(radio, SX127X_REG_PREAMBLE_MSB, c->preamble >> 8);
    sx127x_write(radio, SX127X_REG_PREAMBLE_MSB + 1, c->preamble & 0xFF);
    sx127x_write(radio, SX127X_REG_DETECT_OPT, 0xC3);
    sx127x_write(radio, SX127X_REG_DETECT_THRESH, 0x0A);
    sx127x_write(radio, SX127X_REG_SYNC_WORD, c->sync_word);
    sx127x_write(radio, SX127X_REG_MAX_PAYLOAD, LORA_MAX_PAYLOAD);

    /* Errata 2.1: receiver sensitivity at 500 kHz */
    if(c->bandwidth == LoraBw500k) {
        sx127x_write(radio, 0x36, 0x02);
        sx127x_write(radio, 0x3A, c->frequency_hz >= 779000000 ? 0x64 : 0x7F);
    } else {
        sx127x_write(radio, 0x36, 0x03);
    }

    sx127x_write(radio, SX127X_REG_FIFO_TX_BASE, 0);
    sx127x_write(radio, SX127X_REG_FIFO_RX_BASE, 0);
    sx127x_write(radio, SX127X_REG_IRQ_FLAGS, 0xFF);
}

static void sx127x_tx_start(LoraRadio* radio, const uint8_t* data, size_t size) {
    sx127x_mode(radio, SX127X_MODE_STANDBY);
    sx127x_write(radio, SX127X_REG_FIFO_ADDR, 0);

    uint8_t tx[LORA_MAX_PAYLOAD + 1] = {SX127X_REG_FIFO | 0x80};
    memcpy(&tx[1], data, size);
    radio->hal.transfer(radio->hal.ctx, tx, NULL, size + 1);

    sx127x_write(radio, SX127X_REG_PAYLOAD_LEN, size);
    sx127x_write(radio, SX127X_REG_IRQ_FLAGS, 0xFF);
    rf_switch(radio, false, true);
    sx127x_mode(radio, SX127X_MODE_TX);
}

static void sx127x_rx_start(LoraRadio* radio) {
    sx127x_mode(radio, SX127X_MODE_STANDBY);
    sx127x_write(radio, SX127X_REG_FIFO_ADDR, 0);
    sx127x_write(radio, SX127X_REG_IRQ_FLAGS, 0xFF);
    rf_switch(radio, true, false);
    sx127x_mode(radio, SX127X_MODE_RX_CONT);
}

static LoraRxResult sx127x_rx_poll(LoraRadio* radio, LoraPacket* packet) {
    const uint8_t irq = sx127x_read(radio, SX127X_REG_IRQ_FLAGS);
    if(!(irq & SX127X_IRQ_RX_DONE)) return LoraRxNone;
    sx127x_write(radio, SX127X_REG_IRQ_FLAGS, 0xFF);
    if(irq == 0xFF) return LoraRxNone; /* nothing is driving MISO */
    if(irq & SX127X_IRQ_CRC_ERR) return LoraRxError;

    packet->size = sx127x_read(radio, SX127X_REG_RX_BYTES);
    sx127x_write(radio, SX127X_REG_FIFO_ADDR, sx127x_read(radio, SX127X_REG_FIFO_CURRENT));

    uint8_t tx[LORA_MAX_PAYLOAD + 1] = {SX127X_REG_FIFO};
    uint8_t rx[LORA_MAX_PAYLOAD + 1] = {0};
    radio->hal.transfer(radio->hal.ctx, tx, rx, (size_t)packet->size + 1);
    memcpy(packet->data, &rx[1], packet->size);

    const int8_t snr_raw = (int8_t)sx127x_read(radio, SX127X_REG_PKT_SNR);
    const int16_t offset = radio->config.frequency_hz >= 779000000 ? -157 : -164;
    packet->rssi_dbm = offset + sx127x_read(radio, SX127X_REG_PKT_RSSI);
    if(snr_raw < 0) packet->rssi_dbm += snr_raw / 4;
    packet->snr_db = snr_raw / 4;
    return LoraRxPacket;
}

/* ======================== Public API ======================== */

bool lora_radio_init(LoraRadio* radio, const LoraHal* hal, LoraChip chip) {
    memset(radio, 0, sizeof(*radio));
    radio->hal = *hal;

    rf_switch(radio, false, false);
    if(radio->hal.set_reset) {
        radio->hal.set_reset(radio->hal.ctx, false);
        delay(radio, 2);
        radio->hal.set_reset(radio->hal.ctx, true);
    }
    delay(radio, 10);

    /* The SX126x probe goes first: its bytes are harmless to an SX127x. */
    if((chip == LoraChipAuto || chip == LoraChipSx126x) && sx126x_probe(radio)) {
        radio->chip = LoraChipSx126x;
    } else if((chip == LoraChipAuto || chip == LoraChipSx127x) && sx127x_probe(radio)) {
        radio->chip = LoraChipSx127x;
    } else {
        return false;
    }
    return true;
}

bool lora_radio_configure(LoraRadio* radio, const LoraConfig* config) {
    if(config->frequency_hz < 150000000 || config->frequency_hz > 960000000) return false;
    if(config->bandwidth >= LoraBwCount) return false;
    if(config->spreading_factor < 7 || config->spreading_factor > 12) return false;
    if(config->coding_rate < 5 || config->coding_rate > 8) return false;
    if(config->tcxo > 8) return false;

    radio->config = *config;
    radio->busy_timeout = false;
    if(radio->chip == LoraChipSx126x) {
        sx126x_configure(radio);
    } else if(radio->chip == LoraChipSx127x) {
        sx127x_configure(radio);
    } else {
        return false;
    }
    return !radio->busy_timeout;
}

bool lora_radio_tx_start(LoraRadio* radio, const uint8_t* data, size_t size) {
    if(size == 0 || size > LORA_MAX_PAYLOAD) return false;
    radio->busy_timeout = false;
    if(radio->chip == LoraChipSx126x) {
        sx126x_tx_start(radio, data, size);
    } else {
        sx127x_tx_start(radio, data, size);
    }
    return !radio->busy_timeout;
}

bool lora_radio_tx_done(LoraRadio* radio) {
    bool done;
    if(radio->chip == LoraChipSx126x) {
        const uint16_t irq = sx126x_irq_status(radio);
        done = irq != 0xFFFF && (irq & SX126X_IRQ_TX_DONE);
        if(done) sx126x_clear_irq(radio);
    } else {
        const uint8_t irq = sx127x_read(radio, SX127X_REG_IRQ_FLAGS);
        done = irq != 0xFF && (irq & SX127X_IRQ_TX_DONE);
        if(done) sx127x_write(radio, SX127X_REG_IRQ_FLAGS, 0xFF);
    }
    if(done) rf_switch(radio, false, false);
    return done;
}

void lora_radio_rx_start(LoraRadio* radio) {
    if(radio->chip == LoraChipSx126x) {
        sx126x_rx_start(radio);
    } else {
        sx127x_rx_start(radio);
    }
}

LoraRxResult lora_radio_rx_poll(LoraRadio* radio, LoraPacket* packet) {
    return radio->chip == LoraChipSx126x ? sx126x_rx_poll(radio, packet) :
                                           sx127x_rx_poll(radio, packet);
}

void lora_radio_sleep(LoraRadio* radio) {
    if(radio->chip == LoraChipSx126x) {
        sx126x_standby(radio);
        const uint8_t warm = 0x04;
        /* BUSY stays high in sleep, so do not wait after this command. */
        const uint8_t tx[] = {SX126X_SET_SLEEP, warm};
        radio->hal.transfer(radio->hal.ctx, tx, NULL, sizeof(tx));
        delay(radio, 2);
    } else if(radio->chip == LoraChipSx127x) {
        sx127x_mode(radio, SX127X_MODE_SLEEP);
    }
    rf_switch(radio, false, false);
}

const char* lora_radio_chip_name(LoraChip chip) {
    switch(chip) {
    case LoraChipSx126x:
        return "SX126x";
    case LoraChipSx127x:
        return "SX127x";
    default:
        return "Auto";
    }
}

uint32_t lora_radio_bandwidth_hz(LoraBandwidth bandwidth) {
    return bandwidth < LoraBwCount ? bandwidth_hz[bandwidth] : 0;
}
