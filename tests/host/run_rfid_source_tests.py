"""Exercise the production RDM6300 parser and EM4100 frame builder."""
import importlib.util
import shutil
import subprocess
import sys
from pathlib import Path

root = Path(__file__).resolve().parents[2]
source = (root / "components/furi_hal/furi_hal_rfid.c").read_text(encoding="utf-8")


def function(signature):
    start = source.index(signature)
    end = source.index("{", start) + 1
    depth = 1
    while depth:
        depth += (source[end] == "{") - (source[end] == "}")
        end += 1
    return source[start:end]


fixture = r"""
#include <assert.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

#define BOARD_PIN_NRF24_CE 43
#define BOARD_PIN_NRF24_CSN 44
#define RDM_START 0x02
#define RDM_END 0x03

static const uint8_t available_gpios[] = {1, 2, 43, 44, 7};
static const uint8_t* furi_hal_infrared_selectable_gpios(size_t* count) {
    *count = sizeof(available_gpios) / sizeof(available_gpios[0]);
    return available_gpios;
}
"""
for signature in (
    "static bool rfid_gpio_is_selectable(",
    "static uint8_t hex_char_to_nibble(",
    "static bool rdm_parse_packet(",
    "static void em4100_build_frame(",
):
    fixture += function(signature)

fixture += r"""
int main(void) {
    const uint8_t packet[14] = {
        0x02, '0', '1', '0', '2', '0', '3', '0', '4', '0', '5', '0', '1', 0x03
    };
    uint8_t tag_data[5] = {0};
    assert(rdm_parse_packet(packet, tag_data, sizeof(tag_data)));
    for(size_t i = 0; i < sizeof(tag_data); i++) assert(tag_data[i] == i + 1);
    assert(!rdm_parse_packet(packet, tag_data, 4));

    uint8_t malformed[14];
    for(size_t i = 0; i < sizeof(malformed); i++) malformed[i] = packet[i];
    malformed[5] = 'G';
    assert(!rdm_parse_packet(malformed, tag_data, sizeof(tag_data)));
    malformed[5] = packet[5];
    malformed[12] = '2';
    assert(!rdm_parse_packet(malformed, tag_data, sizeof(tag_data)));

    uint8_t frame[64];
    size_t bit_count = 0;
    em4100_build_frame(tag_data, frame, &bit_count);
    assert(bit_count == 64);
    for(size_t i = 0; i < 9; i++) assert(frame[i] == 1);
    for(size_t row = 0; row < 10; row++) {
        uint8_t parity = 0;
        for(size_t col = 0; col < 4; col++) parity ^= frame[9 + row * 5 + col];
        assert(parity == frame[13 + row * 5]);
    }
    for(size_t col = 0; col < 4; col++) {
        uint8_t parity = 0;
        for(size_t row = 0; row < 10; row++) parity ^= frame[9 + row * 5 + col];
        assert(parity == frame[59 + col]);
    }
    assert(frame[63] == 0);

    assert(rfid_gpio_is_selectable(1));
    assert(rfid_gpio_is_selectable(7));
    assert(!rfid_gpio_is_selectable(43));
    assert(!rfid_gpio_is_selectable(44));
    assert(!rfid_gpio_is_selectable(9));
    puts("PASS: RDM6300 packet validation, EM4100 parity, and GPIO filtering");
}
"""

out = root / "build_host/rfid_source"
out.mkdir(parents=True, exist_ok=True)
test = out / "test.c"
test.write_text(fixture, encoding="utf-8")
exe = out / ("test.exe" if shutil.which("cl") else "test")

if shutil.which("cl"):
    command = ["cl", "/nologo", "/std:c11", "/utf-8", str(test),
               "/Fo" + str(out) + "/", "/Fe" + str(exe)]
elif shutil.which("gcc") or shutil.which("clang"):
    compiler = shutil.which("gcc") or shutil.which("clang")
    command = [compiler, "-std=c11", str(test), "-o", str(exe)]
elif importlib.util.find_spec("ziglang"):
    command = [
        sys.executable,
        "-m",
        "ziglang",
        "cc",
        "-std=c11",
        str(test),
        "-o",
        str(exe),
    ]
else:
    raise RuntimeError("Run from an MSVC, GCC/Clang, or Zig-enabled Python environment.")

subprocess.run(command, check=True)
subprocess.run([str(exe)], check=True)
