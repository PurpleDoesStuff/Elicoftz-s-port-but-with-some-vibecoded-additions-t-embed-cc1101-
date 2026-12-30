/* 14x14 1-bit "Wi-Fi Filter" main-menu icon: a funnel/filter cone. Encoded by
 * hand in the same uncompressed XBM-row format tools/png2icon.py produces
 * (single 0x00 header byte, then ceil(width/8)=2 bytes/row, LSB = leftmost
 * pixel, bit set = inked), since this repo has no PNG asset pipeline for
 * main-menu icons -- see tools/png2icon.py's module docstring. */

#include <assets_icons.h>
#include <icon_i.h>

static const uint8_t A_WifiFilter_14_frame_0[] = {
    0x00, 0xff, 0x3f, 0x01, 0x20, 0x02, 0x10, 0x02, 0x10, 0x04,
    0x08, 0x04, 0x08, 0x08, 0x04, 0x08, 0x04, 0x10, 0x02, 0x10,
    0x02, 0x20, 0x01, 0x20, 0x01, 0xc0, 0x00, 0xc0, 0x00,
};

static const uint8_t* const A_WifiFilter_14_frames[] = {
    A_WifiFilter_14_frame_0,
};

const Icon A_WifiFilter_14 = {
    .width = 14,
    .height = 14,
    .frame_count = 1,
    .frame_rate = 0,
    .frames = A_WifiFilter_14_frames,
};
