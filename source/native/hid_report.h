#ifndef HALFLIFE_HID_REPORT_H
#define HALFLIFE_HID_REPORT_H

#include <stddef.h>
#include <stdint.h>

#define HID_REPORT_BYTES 64
#define HID_KEY_BYTES 32

typedef struct {
    uint16_t Offset;
    uint16_t Usage;
    int32_t Minimum;
    uint8_t Size;
    uint8_t Count;
    uint8_t Kind;
} HID_FIELD;

typedef struct {
    HID_FIELD Fields[32];
    uint16_t Bits;
    uint8_t Id;
    uint8_t FieldCount;
    uint8_t Held[HID_KEY_BYTES];
} HID_FORMAT;

typedef struct {
    HID_FORMAT Formats[12];
    uint8_t Count;
    uint8_t Numbered;
} HID_LAYOUT;

typedef struct {
    uint8_t Keys[HID_KEY_BYTES];
    uint8_t Buttons;
    uint8_t ButtonMask;
    int X, Y, Wheel;
} HID_STATE;

/* kind is the USB boot interface protocol (1 keyboard, 2 mouse). */
int HidParseLayout(HID_LAYOUT *layout, const uint8_t *descriptor, size_t length, unsigned kind);
HID_FORMAT *HidDecodeReport(HID_LAYOUT *layout, const uint8_t *report, unsigned length, HID_STATE *state);

#endif
