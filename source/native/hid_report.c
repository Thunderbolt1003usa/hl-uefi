#include "hid_report.h"

#include <string.h>

enum { KEY_ARRAY, KEY_BITS, BUTTONS, X_AXIS, Y_AXIS, WHEEL };

typedef struct {
    uint32_t Page;
    int32_t Minimum;
    unsigned Size, Count, Id;
} HID_GLOBALS;

typedef struct {
    uint32_t Usages[32];
    uint32_t First, Last;
    unsigned Count;
} HID_LOCALS;

static int32_t Signed(uint32_t value, unsigned bits)
{
    uint32_t sign = 1u << (bits - 1);
    return value & sign ? -(int32_t)(sign - (value & (sign - 1)) - 1) - 1 : (int32_t)value;
}

static HID_FORMAT *FindFormat(HID_LAYOUT *layout, unsigned id)
{
    for (unsigned i = 0; i < layout->Count; ++i) {
        if (layout->Formats[i].Id == id) {
            return &layout->Formats[i];
        }
    }
    return NULL;
}

static int AddField(HID_FORMAT *format, const HID_GLOBALS *global, unsigned bit,
    unsigned count, unsigned type, unsigned usage)
{
    if (format->FieldCount == sizeof(format->Fields) / sizeof(format->Fields[0])) {
        return 0;
    }
    HID_FIELD *field = &format->Fields[format->FieldCount++];
    *field = (HID_FIELD){(uint16_t)bit, (uint16_t)usage, global->Minimum, (uint8_t)global->Size,
        (uint8_t)count, (uint8_t)type};
    return 1;
}

static int AddInput(HID_LAYOUT *layout, const HID_GLOBALS *global, const HID_LOCALS *local,
    unsigned flags, unsigned kind)
{
    unsigned size = global->Size, count = global->Count;
    if (size == 0 || count == 0 || count > HID_REPORT_BYTES * 8 / size) {
        return size == 0 || count == 0;
    }
    HID_FORMAT *format = FindFormat(layout, global->Id);
    if (format == NULL) {
        if (layout->Count == sizeof(layout->Formats) / sizeof(layout->Formats[0])) {
            return 0;
        }
        format = &layout->Formats[layout->Count++];
        format->Id = (uint8_t)global->Id;
        format->Bits = global->Id ? 8 : 0;
    }
    unsigned offset = format->Bits;
    if (size * count > HID_REPORT_BYTES * 8 - offset) {
        return 0;
    }
    format->Bits = (uint16_t)(offset + size * count);
    if ((flags & 1) || size > 32) { // Constant padding or an unsupported field width.
        return 1;
    }
    unsigned page = local->First >> 16;
    unsigned first = local->First & 0xffff, last = local->Last & 0xffff;
    int range = page != 0 && page == local->Last >> 16 && first <= last;
    if (kind == 1 && (flags & 2) == 0 && (range ? page : global->Page) == 7) {
        return count <= 255 && AddField(format, global, offset, count, KEY_ARRAY, first);
    }
    if ((flags & 2) == 0) { // Only keyboards use arrays here.
        return 1;
    }
    if (range && local->Count == 0 && kind == 1 && page == 7 && first < 256) {
        unsigned keys = last < 256 ? last - first + 1 : 256 - first;
        if (keys > count) keys = count;
        if (keys == 256) {
            return AddField(format, global, offset, 255, KEY_BITS, first)
                && AddField(format, global, offset + 255 * size, 1, KEY_BITS, 255);
        }
        return AddField(format, global, offset, keys, KEY_BITS, first);
    }
    for (unsigned i = 0; i < count; ++i) {
        uint32_t usage = i < local->Count ? local->Usages[i]
            : range && i <= last - first ? local->First + i : 0;
        unsigned tag = usage & 0xffff;
        unsigned bit = offset + i * size;
        unsigned type;
        if (kind == 1 && usage >> 16 == 7 && tag < 256) {
            type = KEY_BITS;
        } else if (kind == 2 && usage >> 16 == 9 && tag >= 1 && tag <= 3) {
            type = BUTTONS;
        } else if (kind == 2 && usage >> 16 == 1 && (flags & 4)
            && (tag == 0x30 || tag == 0x31 || tag == 0x38)) {
            type = tag == 0x30 ? X_AXIS : tag == 0x31 ? Y_AXIS : WHEEL;
        } else {
            continue;
        }
        if (!AddField(format, global, bit, 1, type, tag)) {
            return 0;
        }
    }
    return 1;
}

int HidParseLayout(HID_LAYOUT *layout, const uint8_t *descriptor, size_t length, unsigned kind)
{
    HID_GLOBALS global = {0}, stack[4];
    HID_LOCALS local = {0};
    unsigned depth = 0;
    memset(layout, 0, sizeof(*layout));
    for (size_t pos = 0; pos < length;) {
        unsigned prefix = descriptor[pos++];
        if (prefix == 0xfe) { // Skip a long item.
            if (length - pos < 2 || descriptor[pos] > length - pos - 2) return 0;
            pos += 2 + descriptor[pos];
            continue;
        }
        unsigned bytes = prefix & 3;
        if (bytes == 3) bytes = 4;
        if (bytes > length - pos) return 0;
        uint32_t value = 0;
        for (unsigned i = 0; i < bytes; ++i) {
            value |= (uint32_t)descriptor[pos++] << (8 * i);
        }
        switch (prefix & 0xfc) {
        case 0x04: global.Page = value; break;
        case 0x14: global.Minimum = bytes ? Signed(value, bytes * 8) : 0; break;
        case 0x74: global.Size = value; break;
        case 0x84:
            if (value == 0 || value > 255) return 0;
            global.Id = value;
            layout->Numbered = 1;
            break;
        case 0x94: global.Count = value; break;
        case 0xa4:
            if (depth == sizeof(stack) / sizeof(stack[0])) return 0;
            stack[depth++] = global;
            break;
        case 0xb4:
            if (depth == 0) return 0;
            global = stack[--depth];
            break;
        case 0x08:
            if (local.Count < sizeof(local.Usages) / sizeof(local.Usages[0])) {
                local.Usages[local.Count++] = bytes == 4 ? value : (global.Page << 16) | value;
            }
            break;
        case 0x18: local.First = bytes == 4 ? value : (global.Page << 16) | value; break;
        case 0x28: local.Last = bytes == 4 ? value : (global.Page << 16) | value; break;
        case 0x80:
            if (!AddInput(layout, &global, &local, value, kind)) return 0;
            // All main items clear the local state.
            memset(&local, 0, sizeof(local));
            break;
        default:
            if ((prefix & 0x0c) == 0) memset(&local, 0, sizeof(local));
        }
    }
    unsigned axes = 0, keys = 0;
    for (unsigned i = 0; i < layout->Count; ++i) {
        HID_FORMAT *format = &layout->Formats[i];
        if (layout->Numbered && format->Id == 0) return 0;
        for (unsigned j = 0; j < format->FieldCount; ++j) {
            unsigned type = format->Fields[j].Kind;
            if (type == X_AXIS || type == Y_AXIS) axes |= 1u << type;
            if (type == KEY_ARRAY || type == KEY_BITS) ++keys;
        }
    }
    return kind == 1 ? keys != 0 : axes == ((1u << X_AXIS) | (1u << Y_AXIS));
}

static uint32_t ReadBits(const uint8_t *report, unsigned bit, unsigned size)
{
    uint32_t value = 0;
    for (unsigned i = 0; i < size; ++i, ++bit) {
        value |= (uint32_t)((report[bit / 8] >> (bit % 8)) & 1) << i;
    }
    return value;
}

HID_FORMAT *HidDecodeReport(HID_LAYOUT *layout, const uint8_t *report, unsigned length, HID_STATE *state)
{
    if (length == 0) return NULL;
    HID_FORMAT *format = FindFormat(layout, layout->Numbered ? report[0] : 0);
    if (format == NULL || format->FieldCount == 0 || length < (format->Bits + 7u) / 8) return NULL;
    memset(state, 0, sizeof(*state));
    for (unsigned i = 0; i < format->FieldCount; ++i) {
        const HID_FIELD *field = &format->Fields[i];
        for (unsigned j = 0; j < field->Count; ++j) {
            uint32_t raw = ReadBits(report, field->Offset + j * field->Size, field->Size);
            unsigned usage = field->Usage;
            if (field->Kind == KEY_ARRAY || field->Kind == KEY_BITS) {
                if (field->Kind == KEY_ARRAY) {
                    int64_t selected = (field->Minimum < 0 ? (int64_t)Signed(raw, field->Size) : raw)
                        - field->Minimum + usage;
                    if (selected >= 1 && selected <= 3) return NULL; // Rollover or error.
                    if (selected < 4 || selected >= 256) continue;
                    usage = (unsigned)selected;
                } else {
                    if (raw == 0) continue;
                    usage += j;
                }
                if (usage >= 4) state->Keys[usage / 8] |= (uint8_t)(1u << (usage % 8));
            } else if (field->Kind == BUTTONS) {
                unsigned mask = 1u << (usage - 1);
                state->ButtonMask |= (uint8_t)mask;
                if (raw != 0) state->Buttons |= (uint8_t)mask;
            } else {
                int64_t value = field->Minimum < 0 ? (int64_t)Signed(raw, field->Size) : raw;
                int delta = value < -32768 ? -32768 : value > 32767 ? 32767 : (int)value;
                if (field->Kind == X_AXIS) state->X += delta;
                if (field->Kind == Y_AXIS) state->Y += delta;
                if (field->Kind == WHEEL) state->Wheel += delta;
            }
        }
    }
    return format;
}
