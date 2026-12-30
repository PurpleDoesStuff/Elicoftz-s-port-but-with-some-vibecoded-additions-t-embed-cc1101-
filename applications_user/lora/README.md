# LoRa

Send and receive LoRa packets with an external SX1262 or SX1276/RFM95 module.
Built into the T-Embed CC1101 firmware (main menu, "LoRa").

## Wiring

Default ("Qwiic x2", software SPI):

| Module | T-Embed     |
|--------|-------------|
| SCK    | IO18 (SCL)  |
| MOSI   | IO8 (SDA)   |
| NSS    | IO43 (TX)   |
| MISO   | IO44 (RX)   |
| 3V3, GND | either port |

RST and BUSY are optional. RXEN/TXEN can be assigned for modules that need them.

"SPI Bus" uses hardware SPI (SCK 11, MOSI 9, MISO 10, NSS 43). These lines are
not on the Qwiic ports.

## Limitations

- IO8/IO18 also carry the fuel gauge and charger. While the radio is open on
  those pins the I2C driver is removed, so battery readings are not valid.
- On the T-Embed Plus, IO43/IO44 are also the onboard nRF24's CE/CSN.
- Packets are raw LoRa. There is no LoRaWAN or Meshtastic protocol support.
- IRQ flags are polled, DIO lines are not used.

## Code

- `components/lora_radio/` - radio driver, no platform dependencies
- `applications_user/lora/` - app, settings and pin handling
