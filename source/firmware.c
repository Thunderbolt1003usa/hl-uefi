#include "firmware.h"
#include "native/hid_report.h"

#include <IndustryStandard/Usb.h>
#include <Protocol/DevicePath.h>
#include <Protocol/LoadedImage.h>
#include <Protocol/SimplePointer.h>
#include <Protocol/UsbIo.h>
#include <stdarg.h>

unsigned __int64 __rdtsc(void);
#pragma intrinsic(__rdtsc)

#define REPORT_QUEUE_SIZE 64
#define JOURNAL_BUFFER_BYTES (2 * 1024 * 1024)
#define MAX_HID_DEVICES 16
#define HID_KEYBOARD 1
#define HID_MOUSE 2

typedef struct {
    EFI_HANDLE Handle;
    EFI_USB_IO_PROTOCOL *Protocol;
    UINT8 Endpoint;
    UINT8 Number;
    UINT8 AlternateSetting;
    UINT8 Kind;
    UINT16 Vendor;
    UINT16 Product;
    UINT8 OriginalProtocol;
    BOOLEAN RestoreProtocol;
    BOOLEAN ReportMode;
    BOOLEAN Claimed;
    BOOLEAN Active;
    UINT8 Held[8];
    UINT8 Buttons;
    UINTN Interval;
    UINTN PacketSize;
    UINTN Packets;
    UINTN Errors;
    UINTN FirstLength;
    UINT32 PendingErrors;
    UINT8 Recoveries;
    BOOLEAN Logged;
    HID_LAYOUT Layout;
} HID_DEVICE;

typedef struct {
    UINT8 Data[HID_REPORT_BYTES];
    UINT8 Length;
    UINT8 Device;
} HID_REPORT;

typedef struct {
    EFI_SIMPLE_POINTER_PROTOCOL *Protocol;
    UINT8 Buttons;
} FIRMWARE_POINTER;

static EFI_GUID LoadedImageGuid = EFI_LOADED_IMAGE_PROTOCOL_GUID;
static EFI_GUID FileSystemGuid = EFI_SIMPLE_FILE_SYSTEM_PROTOCOL_GUID;
static EFI_GUID GraphicsGuid = EFI_GRAPHICS_OUTPUT_PROTOCOL_GUID;
static EFI_GUID UsbGuid = EFI_USB_IO_PROTOCOL_GUID;
static EFI_GUID PointerGuid = EFI_SIMPLE_POINTER_PROTOCOL_GUID;

static EFI_SYSTEM_TABLE *System;
static EFI_BOOT_SERVICES *Boot;
static EFI_HANDLE Image;
static EFI_FILE_PROTOCOL *Volume;
static EFI_FILE_PROTOCOL *Journal;
static EFI_GRAPHICS_OUTPUT_PROTOCOL *Graphics;
static UINT32 OriginalGraphicsMode;
static FW_PIXEL *ScaledFrame;
static UINTN ScaledFrameCapacity;
static UINTN LastShownWidth;
static UINTN LastShownHeight;
static FIRMWARE_POINTER Pointers[MAX_HID_DEVICES];
static UINTN PointerCount;
static HID_DEVICE Devices[MAX_HID_DEVICES];
static UINTN DeviceCount;
static HID_REPORT Reports[REPORT_QUEUE_SIZE];
static UINTN ReadReport;
static UINTN WriteReport;
static volatile BOOLEAN DroppedReports;
static UINT8 KeyOwners[256];
static UINTN HeldKeys;
static UINT8 PreviousMouseButtons;
static UINTN KeyTransitions, MouseMotions, MouseTransitions, SimultaneousPolls, InputOverflows;
static UINTN ConsoleKeys;
static BOOLEAN UseConsoleKeyboard;
static UINT64 NextInputLog;
static UINT64 StartTicks;
static UINT64 TicksPerMillisecond;
static BOOLEAN JournalFailed;
static CHAR8 JournalBuffer[JOURNAL_BUFFER_BYTES];
static UINTN JournalStart, JournalSize, JournalDiscarded, JournalCommits;
static UINT64 WorstJournalCommit, LastFrame, WorstFrameGap, WorstGop, WorstInput, WorstConsole;
static UINT64 NextFrameReport;
static UINTN FramesPresented, SlowFrames;

static VOID Number(CHAR8 **write, CHAR8 *limit, UINT64 value, UINTN base, UINTN minimum)
{
    static CONST CHAR8 digits[] = "0123456789abcdef";
    CHAR8 reverse[24];
    UINTN length = 0;

    do {
        reverse[length++] = digits[value % base];
        value /= base;
    } while (value != 0 || length < minimum);
    while (length != 0 && *write < limit) {
        *(*write)++ = reverse[--length];
    }
}

static VOID Text(CHAR8 **write, CHAR8 *limit, CONST CHAR8 *text)
{
    while (*write < limit && *text != 0) {
        *(*write)++ = *text++;
    }
}

VOID FwMessage(CONST CHAR16 *text)
{
    if (System->ConOut != NULL) {
        System->ConOut->OutputString(System->ConOut, (CHAR16 *)text);
    }
}

VOID FwPause(UINTN microseconds)
{
    Boot->Stall(microseconds);
}

UINT64 FwMilliseconds(VOID)
{
    UINT64 now = __rdtsc();
    return (now >= StartTicks && TicksPerMillisecond != 0)
        ? (now - StartTicks) / TicksPerMillisecond : 0;
}

double FwSeconds(VOID)
{
    UINT64 now = __rdtsc();
    return now >= StartTicks && TicksPerMillisecond != 0
        ? (double)(now - StartTicks) / ((double)TicksPerMillisecond * 1000.0) : 0.0;
}

VOID *FwAllocate(UINTN bytes)
{
    VOID *memory = NULL;
    EFI_STATUS status = Boot->AllocatePool(EfiLoaderData, bytes, &memory);
    return EFI_ERROR(status) ? NULL : memory;
}

VOID FwFree(VOID *memory)
{
    if (memory != NULL) {
        Boot->FreePool(memory);
    }
}

static BOOLEAN WriteJournal(CONST CHAR8 *line, UINTN length)
{
    UINTN bytes = length;
    return !EFI_ERROR(Journal->Write(Journal, &bytes, (VOID *)line)) && bytes == length;
}

VOID FwCommitJournal(VOID)
{
    UINTN untilWrap;
    UINT64 started;
    UINT64 elapsed;
    if (Journal == NULL || JournalFailed || JournalSize == 0) {
        return;
    }
    started = FwMilliseconds();
    untilWrap = sizeof(JournalBuffer) - JournalStart;
    if (untilWrap > JournalSize) {
        untilWrap = JournalSize;
    }
    JournalFailed = !WriteJournal(JournalBuffer + JournalStart, untilWrap)
        || (untilWrap < JournalSize && !WriteJournal(JournalBuffer, JournalSize - untilWrap))
        || EFI_ERROR(Journal->Flush(Journal));
    elapsed = FwMilliseconds() - started;
    ++JournalCommits;
    if (elapsed > WorstJournalCommit) {
        WorstJournalCommit = elapsed;
    }
    JournalStart = JournalSize = 0;
}

static VOID BufferJournal(CONST CHAR8 *line, UINTN length)
{
    UINTN tail;
    // Retain the most recent complete lines if the session fills the RAM buffer.
    if (length > sizeof(JournalBuffer)) {
        JournalDiscarded += length - sizeof(JournalBuffer);
        line += length - sizeof(JournalBuffer);
        length = sizeof(JournalBuffer);
    }
    if (length > sizeof(JournalBuffer) - JournalSize) {
        UINTN discard = length - (sizeof(JournalBuffer) - JournalSize);
        while (discard < JournalSize && JournalBuffer[(JournalStart + discard - 1) % sizeof(JournalBuffer)] != '\n') {
            ++discard;
        }
        JournalStart = (JournalStart + discard) % sizeof(JournalBuffer);
        JournalSize -= discard;
        JournalDiscarded += discard;
    }
    tail = (JournalStart + JournalSize) % sizeof(JournalBuffer);
    for (UINTN i = 0; i < length; ++i) {
        JournalBuffer[(tail + i) % sizeof(JournalBuffer)] = line[i];
    }
    JournalSize += length;
}

VOID FwEngineLog(CONST CHAR8 *message)
{
    UINTN length = 0;
    if (Journal != NULL && !JournalFailed && message != NULL) {
        while (message[length] != 0) {
            ++length;
        }
        BufferJournal(message, length);
    }
}

VOID FwLog(CONST CHAR8 *format, ...)
{
    CHAR8 line[512];
    CHAR8 *write = line;
    CHAR8 *limit = line + sizeof(line) - 2;
    va_list args;

    if (Journal == NULL || JournalFailed) {
        return;
    }
    *write++ = '[';
    Number(&write, limit, FwMilliseconds(), 10, 1);
    Text(&write, limit, " ms] ");
    va_start(args, format);
    while (*format != 0 && write < limit) {
        CHAR8 c = *format++;
        if (c != '%') {
            *write++ = c;
            continue;
        }
        switch (*format++) {
        case 'a': Text(&write, limit, va_arg(args, CONST CHAR8 *)); break;
        case 'u': Number(&write, limit, va_arg(args, UINTN), 10, 1); break;
        case 'x': Text(&write, limit, "0x"); Number(&write, limit, va_arg(args, UINTN), 16, 1); break;
        case 'd': {
            INTN value = va_arg(args, INTN);
            if (value < 0 && write < limit) {
                *write++ = '-';
            }
            Number(&write, limit, value < 0 ? (UINTN)0 - (UINTN)value : (UINTN)value, 10, 1);
            break;
        }
        case '%': *write++ = '%'; break;
        default: --format; *write++ = '%'; break;
        }
    }
    va_end(args);
    *write++ = '\r';
    *write++ = '\n';
    BufferJournal(line, (UINTN)(write - line));
}

static EFI_STATUS OpenJournal(VOID)
{
    const UINT64 readWrite = EFI_FILE_MODE_READ | EFI_FILE_MODE_WRITE;
    EFI_FILE_PROTOCOL *directory = NULL;
    EFI_TIME time = {0};
    EFI_STATUS status;
    CHAR16 name[32];
    CHAR8 shortName[32];
    CHAR8 *end = shortName + sizeof(shortName) - 1;

    status = Volume->Open(Volume, &directory, L"logs", readWrite | EFI_FILE_MODE_CREATE,
        EFI_FILE_DIRECTORY);
    if (EFI_ERROR(status)) {
        return status;
    }
    System->RuntimeServices->GetTime(&time, NULL);
    for (UINTN index = 0; index < 1000; ++index) {
        EFI_FILE_PROTOCOL *existing = NULL;
        CHAR8 *write = shortName;
        Text(&write, end, "efi-");
        Number(&write, end, time.Year, 10, 4);
        Number(&write, end, time.Month, 10, 2);
        Number(&write, end, time.Day, 10, 2);
        Text(&write, end, "-");
        Number(&write, end, time.Hour, 10, 2);
        Number(&write, end, time.Minute, 10, 2);
        Number(&write, end, time.Second, 10, 2);
        Text(&write, end, "-");
        Number(&write, end, index, 10, 3);
        Text(&write, end, ".log");
        *write = 0;
        for (UINTN ch = 0; ch <= (UINTN)(write - shortName); ++ch) {
            name[ch] = (CHAR16)shortName[ch];
        }
        status = directory->Open(directory, &existing, name, EFI_FILE_MODE_READ, 0);
        if (status == EFI_NOT_FOUND) {
            status = directory->Open(directory, &Journal, name, readWrite | EFI_FILE_MODE_CREATE, 0);
            break;
        }
        if (EFI_ERROR(status)) {
            break;
        }
        existing->Close(existing);
        status = EFI_VOLUME_FULL;
    }
    directory->Close(directory);
    return status;
}

static EFI_STATUS OpenApplicationDirectory(EFI_FILE_PROTOCOL *root, CONST EFI_DEVICE_PATH_PROTOCOL *node)
{
    CHAR16 path[512];
    UINTN chars = 0;
    UINTN separator = 0;

    path[0] = L'\\';
    if (node == NULL) {
        return EFI_INVALID_PARAMETER;
    }
    // Loaded Image can return several consecutive file path nodes.
    for (UINTN index = 0; index < 64 && node->Type != END_DEVICE_PATH_TYPE; ++index) {
        UINTN size = (UINTN)node->Length[0] | ((UINTN)node->Length[1] << 8);
        if (size < sizeof(*node)) {
            return EFI_COMPROMISED_DATA;
        }
        if (node->Type == MEDIA_DEVICE_PATH && node->SubType == MEDIA_FILEPATH_DP) {
            CONST FILEPATH_DEVICE_PATH *filePath = (CONST FILEPATH_DEVICE_PATH *)node;
            UINTN count = (size - SIZE_OF_FILEPATH_DEVICE_PATH) / sizeof(CHAR16);
            UINTN offset = 0;
            if (count == 0 || filePath->PathName[count - 1] != 0) {
                return EFI_COMPROMISED_DATA;
            }
            if (chars != 0 && path[chars - 1] != L'\\' && filePath->PathName[0] != L'\\') {
                if (chars + 1 >= sizeof(path) / sizeof(path[0])) {
                    return EFI_BAD_BUFFER_SIZE;
                }
                separator = chars;
                path[chars++] = L'\\';
            } else if (chars != 0 && path[chars - 1] == L'\\' && filePath->PathName[0] == L'\\') {
                offset = 1;
            }
            for (; offset < count && filePath->PathName[offset] != 0; ++offset) {
                CHAR16 ch = filePath->PathName[offset];
                if (chars + 1 >= sizeof(path) / sizeof(path[0])) {
                    return EFI_BAD_BUFFER_SIZE;
                }
                if (ch == L'\\') {
                    separator = chars;
                }
                path[chars++] = ch;
            }
        }
        node = (CONST EFI_DEVICE_PATH_PROTOCOL *)((CONST UINT8 *)node + size);
    }
    if (chars == 0 || node->Type != END_DEVICE_PATH_TYPE) {
        return EFI_COMPROMISED_DATA;
    }
    if (separator == 0) {
        Volume = root;
        return EFI_SUCCESS;
    }
    path[separator] = 0;
    return root->Open(root, &Volume, path, EFI_FILE_MODE_READ, 0);
}

EFI_STATUS FwInitialize(EFI_HANDLE image, EFI_SYSTEM_TABLE *system)
{
    EFI_LOADED_IMAGE_PROTOCOL *loaded = NULL;
    EFI_SIMPLE_FILE_SYSTEM_PROTOCOL *fileSystem = NULL;
    EFI_FILE_PROTOCOL *root = NULL;
    EFI_STATUS status;
    UINT64 before;
    UINT64 after;

    System = system;
    Boot = system->BootServices;
    Image = image;
    before = __rdtsc();
    FwPause(20000);
    after = __rdtsc();
    if (after > before) {
        TicksPerMillisecond = (after - before) / 20;
    }
    StartTicks = before;
    status = Boot->HandleProtocol(image, &LoadedImageGuid, (VOID **)&loaded);
    if (!EFI_ERROR(status)) {
        status = Boot->HandleProtocol(loaded->DeviceHandle, &FileSystemGuid, (VOID **)&fileSystem);
    }
    if (!EFI_ERROR(status)) {
        status = fileSystem->OpenVolume(fileSystem, &root);
    }
    if (!EFI_ERROR(status)) {
        status = OpenApplicationDirectory(root, loaded->FilePath);
        if (Volume != root) {
            root->Close(root);
        }
    }
    if (!EFI_ERROR(status)) {
        status = OpenJournal();
    }
    if (EFI_ERROR(status)) {
        FwMessage(L"Unable to open logs next to the EFI application.\r\n");
        return status;
    }
    FwLog("Half-Life UEFI platform diagnostics; firmware revision %x; TSC ticks/ms %u",
        (UINTN)system->FirmwareRevision, (UINTN)TicksPerMillisecond);
    return EFI_SUCCESS;
}

EFI_FILE_PROTOCOL *FwVolume(VOID)
{
    return Volume;
}

EFI_STATUS FwSelectVideo(UINT32 desiredWidth, UINT32 desiredHeight)
{
    EFI_STATUS status = EFI_SUCCESS;
    UINT32 selected;

    if (Graphics == NULL) {
        status = Boot->HandleProtocol(System->ConsoleOutHandle, &GraphicsGuid, (VOID **)&Graphics);
        if (EFI_ERROR(status)) {
            status = Boot->LocateProtocol(&GraphicsGuid, NULL, (VOID **)&Graphics);
        }
        if (EFI_ERROR(status)) {
            FwLog("GOP unavailable: %x", (UINTN)status);
            return status;
        }
        OriginalGraphicsMode = Graphics->Mode->Mode;
    }
    selected = Graphics->Mode->Mode;
    for (UINT32 mode = 0; mode < Graphics->Mode->MaxMode; ++mode) {
        EFI_GRAPHICS_OUTPUT_MODE_INFORMATION *info = NULL;
        UINTN length = 0;
        status = Graphics->QueryMode(Graphics, mode, &length, &info);
        if (EFI_ERROR(status)) {
            FwLog("GOP mode %u query: %x", (UINTN)mode, (UINTN)status);
            continue;
        }
        FwLog("GOP mode %u: %ux%u pitch %u format %u", (UINTN)mode,
            (UINTN)info->HorizontalResolution, (UINTN)info->VerticalResolution,
            (UINTN)info->PixelsPerScanLine, (UINTN)info->PixelFormat);
        if (info->HorizontalResolution == desiredWidth && info->VerticalResolution == desiredHeight) {
            selected = mode;
        }
        Boot->FreePool(info);
    }
    if (selected != Graphics->Mode->Mode) {
        status = Graphics->SetMode(Graphics, selected);
        if (EFI_ERROR(status)) {
            FwLog("GOP set mode %u failed: %x; using current mode", (UINTN)selected, (UINTN)status);
        }
    }
    LastShownWidth = 0;
    LastShownHeight = 0;
    FwLog("Selected GOP mode %u: %ux%u", (UINTN)Graphics->Mode->Mode,
        (UINTN)Graphics->Mode->Info->HorizontalResolution,
        (UINTN)Graphics->Mode->Info->VerticalResolution);
    return EFI_SUCCESS;
}

static EFI_STATUS PresentFrame(FW_PIXEL *pixels, UINTN width, UINTN height)
{
    UINTN screenWidth;
    UINTN screenHeight;
    UINTN shownWidth;
    UINTN shownHeight;
    UINTN stride;
    EFI_GRAPHICS_OUTPUT_BLT_PIXEL black = {0, 0, 0, 0};

    if (Graphics == NULL || pixels == NULL || width == 0 || height == 0) {
        return EFI_INVALID_PARAMETER;
    }
    screenWidth = Graphics->Mode->Info->HorizontalResolution;
    screenHeight = Graphics->Mode->Info->VerticalResolution;
    if (screenWidth > 16384 || screenHeight > 16384 || width > 16384 || height > 16384) {
        return EFI_UNSUPPORTED;
    }
    if (screenWidth * height <= screenHeight * width) {
        shownWidth = screenWidth;
        shownHeight = height * screenWidth / width;
    } else {
        shownWidth = width * screenHeight / height;
        shownHeight = screenHeight;
    }
    if (shownWidth == 0 || shownHeight == 0) {
        return EFI_UNSUPPORTED;
    }
    if ((shownWidth < screenWidth || shownHeight < screenHeight)
        && (shownWidth != LastShownWidth || shownHeight != LastShownHeight)) {
        EFI_STATUS status = Graphics->Blt(Graphics, &black, EfiBltVideoFill, 0, 0, 0, 0,
            screenWidth, screenHeight, 0);
        if (EFI_ERROR(status)) {
            return status;
        }
    }
    if (shownWidth != width || shownHeight != height) {
        UINTN capacity = shownWidth * shownHeight * sizeof(*pixels);
        if (capacity > ScaledFrameCapacity) {
            FW_PIXEL *newFrame = FwAllocate(capacity);
            if (newFrame == NULL) {
                return EFI_OUT_OF_RESOURCES;
            }
            FwFree(ScaledFrame);
            ScaledFrame = newFrame;
            ScaledFrameCapacity = capacity;
        }
        UINTN stepX = (width << 16) / shownWidth;
        UINTN stepY = (height << 16) / shownHeight;
        UINTN sourceY = 0;
        for (UINTN y = 0; y < shownHeight; ++y, sourceY += stepY) {
            FW_PIXEL *destination = ScaledFrame + y * shownWidth;
            CONST FW_PIXEL *source = pixels + (sourceY >> 16) * width;
            UINTN sourceX = 0;
            for (UINTN x = 0; x < shownWidth; ++x, sourceX += stepX) {
                destination[x] = source[sourceX >> 16];
            }
        }
        pixels = ScaledFrame;
    }
    stride = shownWidth * sizeof(*pixels);
    LastShownWidth = shownWidth;
    LastShownHeight = shownHeight;
    return Graphics->Blt(Graphics, (EFI_GRAPHICS_OUTPUT_BLT_PIXEL *)pixels, EfiBltBufferToVideo, 0, 0,
        (screenWidth - shownWidth) / 2, (screenHeight - shownHeight) / 2,
        shownWidth, shownHeight, stride);
}

EFI_STATUS FwPresent(FW_PIXEL *pixels, UINTN width, UINTN height)
{
    UINT64 started = FwMilliseconds();
    EFI_STATUS status = PresentFrame(pixels, width, height);
    UINT64 ended = FwMilliseconds();
    UINT64 duration = ended - started;

    if (duration > WorstGop) {
        WorstGop = duration;
    }
    if (!EFI_ERROR(status) && FramesPresented++ == 0) {
        FwLog("First frame presented; journal buffered in RAM until exit");
        FwCommitJournal();
        LastFrame = FwMilliseconds();
        return status;
    }
    if (LastFrame != 0) {
        UINT64 gap = ended - LastFrame;
        if (gap > WorstFrameGap) {
            WorstFrameGap = gap;
        }
        if (gap >= 150) {
            ++SlowFrames;
            if (ended >= NextFrameReport) {
                NextFrameReport = ended + 500;
                FwLog("Frame pause: %u ms between frames, GOP and scaling %u ms; input max %u ms, console max %u ms",
                    (UINTN)gap, (UINTN)duration, (UINTN)WorstInput, (UINTN)WorstConsole);
            }
        }
    }
    LastFrame = ended;
    return status;
}

static EFI_STATUS EFIAPI OnReport(VOID *data, UINTN length, VOID *context, UINT32 status)
{
    HID_DEVICE *device = context;
    HID_REPORT *report;
    UINTN next;

    if (!device->Active) {
        return EFI_SUCCESS;
    }
    if (status != EFI_USB_NOERROR) {
        if (status & ~(EFI_USB_ERR_NAK | EFI_USB_ERR_TIMEOUT)) {
            device->PendingErrors |= status;
            ++device->Errors;
        }
        return EFI_SUCCESS;
    }
    if (data == NULL || length == 0) {
        return EFI_SUCCESS;
    }
    if (device->Packets++ == 0) {
        device->FirstLength = length;
    }
    next = (WriteReport + 1) % REPORT_QUEUE_SIZE;
    if (next == ReadReport) {
        DroppedReports = TRUE;
        return EFI_SUCCESS;
    }
    report = &Reports[WriteReport];
    report->Device = (UINT8)(device - Devices);
    // Keep the boot prefix or the full report selected by the descriptor.
    UINTN capacity = device->ReportMode ? sizeof(report->Data) : sizeof(device->Held);
    report->Length = (UINT8)(length < capacity ? length : capacity);
    for (UINTN i = 0; i < report->Length; ++i) {
        report->Data[i] = ((UINT8 *)data)[i];
    }
    WriteReport = next;
    return EFI_SUCCESS;
}

static EFI_STATUS HidProtocol(HID_DEVICE *device, BOOLEAN set, UINT8 *protocol)
{
    EFI_USB_DEVICE_REQUEST request = {0};
    UINT32 result = 0;

    request.RequestType = set ? 0x21 : 0xa1;
    request.Request = set ? 0x0b : 0x03;
    request.Value = set ? *protocol : 0;
    request.Index = device->Number;
    request.Length = set ? 0 : 1;
    return device->Protocol->UsbControlTransfer(device->Protocol, &request,
        set ? EfiUsbNoData : EfiUsbDataIn, 250, set ? NULL : protocol, request.Length, &result);
}

static EFI_STATUS ReadUsbDescriptor(HID_DEVICE *device, UINT8 requestType, UINT16 value,
    UINT16 index, UINT8 *data, UINT16 size)
{
    EFI_USB_DEVICE_REQUEST request = {0};
    UINT32 result = 0;
    request.RequestType = requestType;
    request.Request = USB_REQ_GET_DESCRIPTOR;
    request.Value = value;
    request.Index = index;
    request.Length = size;
    return device->Protocol->UsbControlTransfer(device->Protocol, &request,
        EfiUsbDataIn, 250, data, size, &result);
}

static UINT16 HidReportSize(CONST UINT8 *header, UINTN size)
{
    if (size < 9 || header[1] != 0x21) return 0;
    for (UINTN i = 6; i + 2 < size; i += 3) {
        if (header[i] == 0x22) return (UINT16)(header[i + 1] | header[i + 2] << 8);
    }
    return 0;
}

static UINT16 HidReportSizeFromConfig(HID_DEVICE *device)
{
    EFI_USB_CONFIG_DESCRIPTOR active;
    EFI_USB_DEVICE_DESCRIPTOR usb;
    UINT8 raw[4096];
    EFI_USB_IO_PROTOCOL *io = device->Protocol;
    if (EFI_ERROR(io->UsbGetConfigDescriptor(io, &active))
        || EFI_ERROR(io->UsbGetDeviceDescriptor(io, &usb))
        || active.TotalLength < sizeof(active) || active.TotalLength > sizeof(raw)) {
        return 0;
    }
    for (UINTN index = 0; index < usb.NumConfigurations; ++index) {
        UINT16 value = (UINT16)((USB_DESC_TYPE_CONFIG << 8) | index);
        if (EFI_ERROR(ReadUsbDescriptor(device, 0x80, value, 0, raw, sizeof(active)))
            || raw[5] != active.ConfigurationValue) {
            continue;
        }
        if (EFI_ERROR(ReadUsbDescriptor(device, 0x80, value, 0, raw, active.TotalLength))) return 0;
        BOOLEAN selected = FALSE;
        for (UINTN offset = 0; offset + 2 <= active.TotalLength;) {
            CONST UINT8 *item = raw + offset;
            UINTN size = item[0];
            if (size < 2 || size > active.TotalLength - offset) return 0;
            if (item[1] == USB_DESC_TYPE_INTERFACE && size >= sizeof(EFI_USB_INTERFACE_DESCRIPTOR)) {
                selected = item[2] == device->Number && item[3] == device->AlternateSetting;
            }
            if (selected && item[1] == 0x21) return HidReportSize(item, size);
            offset += size;
        }
        break;
    }
    return 0;
}

static EFI_STATUS ReadHidLayout(HID_DEVICE *device)
{
    UINT8 header[9] = {0};
    UINT8 descriptor[1024] = {0};
    EFI_STATUS status = ReadUsbDescriptor(device, 0x81, 0x2100, device->Number, header, sizeof(header));
    UINT16 size = EFI_ERROR(status) ? 0 : HidReportSize(header, sizeof(header));
    if (size == 0) size = HidReportSizeFromConfig(device);
    if (size == 0 || size > sizeof(descriptor)) return EFI_UNSUPPORTED;
    status = ReadUsbDescriptor(device, 0x81, 0x2200, device->Number, descriptor, size);
    if (EFI_ERROR(status)) return status;
    return HidParseLayout(&device->Layout, descriptor, size, device->Kind) ? EFI_SUCCESS : EFI_UNSUPPORTED;
}

static VOID SetKeyboardIdle(HID_DEVICE *device)
{
    EFI_USB_DEVICE_REQUEST request = {0};
    UINT32 result = 0;
    request.RequestType = 0x21;
    request.Request = 0x0a; // SET_IDLE, only report a change for all report IDs.
    request.Index = device->Number;
    EFI_STATUS status = device->Protocol->UsbControlTransfer(device->Protocol, &request,
        EfiUsbNoData, 250, NULL, 0, &result);
    if (EFI_ERROR(status)) {
        FwLog("USB HID keyboard SET_IDLE %x:%x interface %u: %x", (UINTN)device->Vendor,
            (UINTN)device->Product, (UINTN)device->Number, (UINTN)status);
    }
}

static VOID StopHid(HID_DEVICE *device)
{
    if (device->Active) {
        device->Active = FALSE;
        device->Protocol->UsbAsyncInterruptTransfer(device->Protocol, device->Endpoint,
            FALSE, 0, 0, NULL, NULL);
    }
    if (device->RestoreProtocol) {
        HidProtocol(device, TRUE, &device->OriginalProtocol);
        device->RestoreProtocol = FALSE;
    }
    if (device->Claimed) {
        Boot->CloseProtocol(device->Handle, &UsbGuid, Image, NULL);
        Boot->ConnectController(device->Handle, NULL, NULL, FALSE);
        device->Claimed = FALSE;
    }
}

static EFI_STATUS SubmitHid(HID_DEVICE *device)
{
    device->Active = TRUE;
    EFI_STATUS status = device->Protocol->UsbAsyncInterruptTransfer(device->Protocol, device->Endpoint,
        TRUE, device->Interval, device->PacketSize, OnReport, device);
    if (EFI_ERROR(status)) {
        device->Active = FALSE;
    }
    return status;
}

static EFI_STATUS StartHid(HID_DEVICE *device, EFI_USB_ENDPOINT_DESCRIPTOR *endpoint, BOOLEAN forceReportMode)
{
    UINT8 protocol = 0;
    EFI_STATUS status;

    device->ReportMode = FALSE;
    device->PacketSize = endpoint->MaxPacketSize & 0x7ff;
    device->Interval = endpoint->Interval == 0 ? 8 : endpoint->Interval;
    if (device->PacketSize < (device->Kind == HID_KEYBOARD ? 8 : 3)) {
        return EFI_UNSUPPORTED;
    }
    // The firmware HID driver and the application must not poll the same endpoint.
    status = Boot->OpenProtocol(device->Handle, &UsbGuid, (VOID **)&device->Protocol,
        Image, NULL, EFI_OPEN_PROTOCOL_EXCLUSIVE);
    if (EFI_ERROR(status)) {
        FwLog("USB HID exclusive open endpoint %x: %x", (UINTN)device->Endpoint, (UINTN)status);
        return status;
    }
    device->Claimed = TRUE;
    status = HidProtocol(device, FALSE, &device->OriginalProtocol);
    BOOLEAN originalKnown = !EFI_ERROR(status);
    if (!originalKnown) {
        device->OriginalProtocol = 1;
    }
    // These receivers have delivered non-boot data even after boot-mode setup.
    if (forceReportMode || (device->Vendor == 0x1532 && device->Product == 0x00ab)
        || (device->Vendor == 0x046d && device->Product == 0xc54d)) {
        status = ReadHidLayout(device);
        if (!EFI_ERROR(status)) {
            protocol = 1;
            status = HidProtocol(device, TRUE, &protocol);
            device->ReportMode = !EFI_ERROR(status);
        }
        FwLog("HID report mode %x:%x interface %u: %x, formats %u", (UINTN)device->Vendor,
            (UINTN)device->Product, (UINTN)device->Number, (UINTN)status,
            (UINTN)(device->ReportMode ? device->Layout.Count : 0));
    }
    if (!device->ReportMode) {
        protocol = 0;
        status = !originalKnown || device->OriginalProtocol != protocol
            ? HidProtocol(device, TRUE, &protocol) : EFI_SUCCESS;
    }
    device->RestoreProtocol = !originalKnown || device->OriginalProtocol != protocol;
    if (!EFI_ERROR(status)) {
        if (device->Kind == HID_KEYBOARD) {
            SetKeyboardIdle(device);
        }
        status = SubmitHid(device);
    }
    if (EFI_ERROR(status)) {
        StopHid(device);
    }
    return status;
}

static VOID FindFirmwarePointers(VOID)
{
    EFI_HANDLE *handles = NULL;
    UINTN count = 0;
    EFI_STATUS status = Boot->LocateHandleBuffer(ByProtocol, &PointerGuid, NULL, &count, &handles);
    for (UINTN i = 0; !EFI_ERROR(status) && i < count && PointerCount < MAX_HID_DEVICES; ++i) {
        EFI_SIMPLE_POINTER_PROTOCOL *pointer = NULL;
        if (!EFI_ERROR(Boot->HandleProtocol(handles[i], &PointerGuid, (VOID **)&pointer))) {
            Pointers[PointerCount++].Protocol = pointer;
        }
    }
    if (handles != NULL) {
        Boot->FreePool(handles);
    }
    FwLog("Simple Pointer fallback: %x, handles %u", (UINTN)status, PointerCount);
}

EFI_STATUS FwInputStart(UINT8 firmwareOnly, UINT8 forceReportMode)
{
    EFI_HANDLE *handles = NULL;
    UINTN count = 0;
    UINTN keyboards = 0, mice = 0;
    EFI_STATUS status = firmwareOnly ? EFI_SUCCESS : Boot->LocateHandleBuffer(ByProtocol, &UsbGuid, NULL, &count, &handles);

    if (!EFI_ERROR(status) && handles != NULL) {
        for (UINTN h = 0; h < count; ++h) {
            EFI_USB_IO_PROTOCOL *usb = NULL;
            EFI_USB_INTERFACE_DESCRIPTOR interface = {0};
            EFI_USB_DEVICE_DESCRIPTOR descriptor = {0};
            HID_DEVICE *device;
            if (EFI_ERROR(Boot->HandleProtocol(handles[h], &UsbGuid, (VOID **)&usb))
                || EFI_ERROR(usb->UsbGetInterfaceDescriptor(usb, &interface))) {
                continue;
            }
            usb->UsbGetDeviceDescriptor(usb, &descriptor);
            FwLog("USB VID %x PID %x interface %u class %x subclass %x protocol %x", (UINTN)descriptor.IdVendor,
                (UINTN)descriptor.IdProduct, (UINTN)interface.InterfaceNumber, (UINTN)interface.InterfaceClass,
                (UINTN)interface.InterfaceSubClass, (UINTN)interface.InterfaceProtocol);
            if (interface.InterfaceClass != 3 || interface.InterfaceSubClass != 1
                || (interface.InterfaceProtocol != HID_KEYBOARD && interface.InterfaceProtocol != HID_MOUSE)
                || DeviceCount == MAX_HID_DEVICES) {
                continue;
            }
            device = &Devices[DeviceCount];
            for (UINT8 i = 0; i < interface.NumEndpoints; ++i) {
                EFI_USB_ENDPOINT_DESCRIPTOR endpoint = {0};
                if (EFI_ERROR(usb->UsbGetEndpointDescriptor(usb, i, &endpoint))
                    || (endpoint.EndpointAddress & USB_ENDPOINT_DIR_IN) == 0
                    || (endpoint.Attributes & USB_ENDPOINT_TYPE_MASK) != USB_ENDPOINT_INTERRUPT) {
                    continue;
                }
                device->Handle = handles[h];
                device->Protocol = usb;
                device->Endpoint = endpoint.EndpointAddress;
                device->Number = interface.InterfaceNumber;
                device->AlternateSetting = interface.AlternateSetting;
                device->Kind = interface.InterfaceProtocol;
                device->Vendor = descriptor.IdVendor;
                device->Product = descriptor.IdProduct;
                status = StartHid(device, &endpoint, forceReportMode);
                FwLog("USB HID %a %x:%x interface %u endpoint %x packet size %u interval %u: %x",
                    device->Kind == HID_MOUSE ? "mouse" : "keyboard", (UINTN)device->Vendor,
                    (UINTN)device->Product, (UINTN)device->Number, (UINTN)device->Endpoint,
                    device->PacketSize, device->Interval, (UINTN)status);
                if (device->Active) {
                    ++DeviceCount;
                    if (device->Kind == HID_KEYBOARD) {
                        ++keyboards;
                    } else {
                        ++mice;
                    }
                    break;
                }
            }
        }
        Boot->FreePool(handles);
    } else if (EFI_ERROR(status)) {
        FwLog("USB I/O enumeration: %x", (UINTN)status);
    }
    // Unclaimed devices may still be driven by firmware alongside raw USB devices.
    FindFirmwarePointers();
    UseConsoleKeyboard = System->ConIn != NULL;
    FwLog("Input ready: raw keyboard=%u raw mouse=%u simple pointer=%u console keyboard=%u firmware-only=%u",
        keyboards, mice, PointerCount, (UINTN)UseConsoleKeyboard, (UINTN)firmwareOnly);
    NextInputLog = FwMilliseconds() + 8000;
    return keyboards != 0 || System->ConIn != NULL ? EFI_SUCCESS : EFI_UNSUPPORTED;
}

static BOOLEAN ContainsKey(CONST UINT8 *report, UINT8 usage)
{
    if (usage >= 0xe0 && usage <= 0xe7) {
        return (report[0] & (1 << (usage - 0xe0))) != 0;
    }
    for (UINTN i = 2; i < 8; ++i) {
        if (report[i] == usage) {
            return TRUE;
        }
    }
    return FALSE;
}

static VOID Key(FW_INPUT *input, UINT8 usage, BOOLEAN pressed)
{
    if (pressed) {
        if (KeyOwners[usage]++ != 0) {
            return;
        }
        HeldKeys += (usage < 0xe0);
    } else {
        if (KeyOwners[usage] == 0 || --KeyOwners[usage] != 0) {
            return;
        }
        HeldKeys -= (usage < 0xe0);
    }
    if (input->KeyCount == sizeof(input->Keys) / sizeof(input->Keys[0])) {
        input->LostReports = TRUE;
        return;
    }
    input->Keys[input->KeyCount].Usage = usage;
    input->Keys[input->KeyCount++].Pressed = pressed;
}

static VOID DecodeKeyboard(FW_INPUT *input, UINT8 *held, CONST UINT8 *report)
{
    for (UINTN i = 2; i < 8; ++i) {
        if (report[i] >= 1 && report[i] <= 3) {
            return; // rollover/error report, retain last valid keys
        }
    }
    for (UINTN i = 0; i < 8; ++i) {
        UINT8 modifier = (UINT8)(1 << i);
        if (((held[0] ^ report[0]) & modifier) != 0) {
            Key(input, (UINT8)(0xe0 + i), (report[0] & modifier) != 0);
        }
    }
    for (UINTN i = 2; i < 8; ++i) {
        if (held[i] != 0 && !ContainsKey(report, held[i])) {
            Key(input, held[i], FALSE);
        }
        if (report[i] != 0 && !ContainsKey(held, report[i])) {
            Key(input, report[i], TRUE);
        }
    }
    for (UINTN i = 0; i < 8; ++i) {
        held[i] = report[i];
    }
}

static VOID ApplyReportKeys(FW_INPUT *input, HID_FORMAT *format, CONST UINT8 *keys)
{
    for (UINTN i = 0; i < HID_KEY_BYTES; ++i) {
        UINT8 changed = format->Held[i] ^ keys[i];
        for (UINTN bit = 0; changed != 0; ++bit, changed >>= 1) {
            if (changed & 1) {
                Key(input, (UINT8)(i * 8 + bit), (keys[i] & (1u << bit)) != 0);
            }
        }
        format->Held[i] = keys[i];
    }
}

static VOID DecodeExtended(FW_INPUT *input, HID_DEVICE *device, CONST HID_REPORT *report)
{
    HID_STATE state;
    HID_FORMAT *format = HidDecodeReport(&device->Layout, report->Data, report->Length, &state);
    if (format == NULL) return;
    if (device->Kind == HID_KEYBOARD) {
        ApplyReportKeys(input, format, state.Keys);
    } else {
        device->Buttons = (device->Buttons & ~state.ButtonMask) | state.Buttons;
        input->MouseX += state.X;
        input->MouseY += state.Y;
        input->Wheel += state.Wheel;
    }
}

static VOID RecoverHid(HID_DEVICE *device, UINT32 errors)
{
    EFI_USB_DEVICE_REQUEST request = {0};
    EFI_STATUS status;
    UINT32 result;

    device->Active = FALSE;
    status = device->Protocol->UsbAsyncInterruptTransfer(device->Protocol, device->Endpoint,
        FALSE, 0, 0, NULL, NULL);
    if (!EFI_ERROR(status) && (errors & EFI_USB_ERR_STALL)) {
        request.RequestType = 0x02; // Standard request to endpoint.
        request.Request = 1; // CLEAR_FEATURE(ENDPOINT_HALT).
        request.Index = device->Endpoint;
        status = device->Protocol->UsbControlTransfer(device->Protocol, &request,
            EfiUsbNoData, 100, NULL, 0, &result);
    }
    if (!EFI_ERROR(status)) {
        status = SubmitHid(device);
    }
    FwLog("USB HID endpoint %x error flags %x recovery %u status %x", (UINTN)device->Endpoint,
        (UINTN)errors, (UINTN)device->Recoveries, (UINTN)status);
}

static VOID InputHealth(FW_INPUT *input)
{
    struct {
        UINTN Packets, FirstLength;
        UINT32 Errors;
    } sample[MAX_HID_DEVICES];
    UINT64 now = FwMilliseconds();
    BOOLEAN periodic = now >= NextInputLog;
    UINTN keyboardPackets = 0, mousePackets = 0, errors = 0;
    EFI_TPL oldTpl = Boot->RaiseTPL(TPL_NOTIFY);

    for (UINTN i = 0; i < DeviceCount; ++i) {
        HID_DEVICE *device = &Devices[i];
        sample[i].Packets = device->Packets;
        sample[i].FirstLength = device->FirstLength;
        sample[i].Errors = device->PendingErrors;
        errors += device->Errors;
        device->PendingErrors = 0;
    }
    Boot->RestoreTPL(oldTpl);
    for (UINTN i = 0; i < DeviceCount; ++i) {
        HID_DEVICE *device = &Devices[i];
        UINTN packets = sample[i].Packets;
        UINT32 pending = sample[i].Errors;
        if (device->Kind == HID_KEYBOARD) {
            keyboardPackets += packets;
        } else {
            mousePackets += packets;
        }
        if (packets != 0 && !device->Logged) {
            device->Logged = TRUE;
            FwLog("USB HID first packet: %a %x:%x interface %u endpoint %x bytes %u",
                device->Kind == HID_KEYBOARD ? "keyboard" : "mouse", (UINTN)device->Vendor,
                (UINTN)device->Product, (UINTN)device->Number,
                (UINTN)device->Endpoint, sample[i].FirstLength);
        }
        if (pending != 0 && device->Active && device->Recoveries < 2) {
            CONST UINT8 empty[HID_KEY_BYTES] = {0};
            ++device->Recoveries;
            if (device->Kind == HID_KEYBOARD) {
                if (device->ReportMode) {
                    for (UINTN j = 0; j < device->Layout.Count; ++j) {
                        ApplyReportKeys(input, &device->Layout.Formats[j], empty);
                    }
                } else {
                    DecodeKeyboard(input, device->Held, empty);
                }
            }
            device->Buttons = 0;
            RecoverHid(device, pending);
        }
    }
    if (periodic) {
        NextInputLog = now + 15000;
        FwLog("Input health: USB keyboard packets %u, USB mouse packets %u, USB errors %u, console keys %u, key transitions %u, mouse motions %u",
            keyboardPackets, mousePackets, errors, ConsoleKeys, KeyTransitions, MouseMotions);
    }
}

UINT8 FwInputPending(VOID)
{
    return ReadReport != WriteReport;
}

VOID FwInputPoll(FW_INPUT *input)
{
    EFI_SIMPLE_POINTER_STATE pointer;
    EFI_TPL oldTpl;
    UINT64 started = FwMilliseconds();

    input->KeyCount = 0;
    input->MouseX = 0;
    input->MouseY = 0;
    input->Wheel = 0;
    input->Buttons = 0;
    oldTpl = Boot->RaiseTPL(TPL_NOTIFY);
    input->LostReports = DroppedReports;
    DroppedReports = FALSE;
    while (ReadReport != WriteReport) {
        HID_REPORT *report = &Reports[ReadReport];
        HID_DEVICE *device = &Devices[report->Device];
        if (device->ReportMode) {
            DecodeExtended(input, device, report);
        } else if (device->Kind == HID_KEYBOARD && report->Length == 8) {
            DecodeKeyboard(input, device->Held, report->Data);
        } else if (device->Kind == HID_MOUSE && report->Length >= 3) {
            device->Buttons = report->Data[0] & 7;
            input->MouseX += (INT8)report->Data[1];
            input->MouseY += (INT8)report->Data[2];
            if (report->Length >= 4) {
                input->Wheel += (INT8)report->Data[3];
            }
        }
        ReadReport = (ReadReport + 1) % REPORT_QUEUE_SIZE;
    }
    Boot->RestoreTPL(oldTpl);
    InputHealth(input);
    for (UINTN i = 0; i < DeviceCount; ++i) {
        input->Buttons |= Devices[i].Buttons;
    }
    for (UINTN i = 0; i < PointerCount; ++i) {
        FIRMWARE_POINTER *source = &Pointers[i];
        if (!EFI_ERROR(source->Protocol->GetState(source->Protocol, &pointer))) {
            input->MouseX += pointer.RelativeMovementX;
            input->MouseY += pointer.RelativeMovementY;
            input->Wheel += pointer.RelativeMovementZ;
            source->Buttons = (UINT8)((pointer.LeftButton ? 1 : 0) | (pointer.RightButton ? 2 : 0));
        }
        input->Buttons |= source->Buttons;
    }
    KeyTransitions += input->KeyCount;
    if (input->Buttons != PreviousMouseButtons) {
        ++MouseTransitions;
        PreviousMouseButtons = input->Buttons;
    }
    if (input->MouseX != 0 || input->MouseY != 0) {
        ++MouseMotions;
        SimultaneousPolls += (HeldKeys != 0);
    }
    if (input->LostReports) {
        ++InputOverflows;
    }
    UINT64 elapsed = FwMilliseconds() - started;
    if (elapsed > WorstInput) {
        WorstInput = elapsed;
    }
}

UINT8 FwReadConsoleKey(UINT16 *scanCode, UINT16 *character)
{
    EFI_INPUT_KEY key;
    if (!UseConsoleKeyboard) {
        return FALSE;
    }
    UINT64 started = FwMilliseconds();
    EFI_STATUS status = System->ConIn->ReadKeyStroke(System->ConIn, &key);
    UINT64 elapsed = FwMilliseconds() - started;
    if (elapsed > WorstConsole) {
        WorstConsole = elapsed;
    }
    if (EFI_ERROR(status)) {
        return FALSE;
    }
    if (ConsoleKeys++ == 0) {
        FwLog("UEFI text console delivered its first key");
    }
    *scanCode = key.ScanCode;
    *character = key.UnicodeChar;
    return TRUE;
}

BOOLEAN FwConsoleEscape(VOID)
{
    EFI_INPUT_KEY key;
    return System->ConIn != NULL
        && !EFI_ERROR(System->ConIn->ReadKeyStroke(System->ConIn, &key))
        && key.ScanCode == SCAN_ESC;
}

VOID FwShutdown(VOID)
{
    FwLog("Frame totals: %u frames, %u gaps >=150 ms, max gap %u ms, max GOP and scaling %u ms, max input %u ms, max console %u ms",
        FramesPresented, SlowFrames, (UINTN)WorstFrameGap, (UINTN)WorstGop, (UINTN)WorstInput, (UINTN)WorstConsole);
    FwLog("Journal before shutdown: %u commits, max %u ms, %u bytes discarded",
        JournalCommits, (UINTN)WorstJournalCommit, JournalDiscarded);
    FwLog("Input totals: key transitions %u, mouse motion %u, button transitions %u, simultaneous polls %u, overflow %u",
        KeyTransitions, MouseMotions, MouseTransitions, SimultaneousPolls, InputOverflows);
    while (DeviceCount != 0) {
        StopHid(&Devices[--DeviceCount]);
    }
    FwFree(ScaledFrame);
    ScaledFrame = NULL;
    ScaledFrameCapacity = 0;
    if (Graphics != NULL && Graphics->Mode->Mode != OriginalGraphicsMode) {
        EFI_STATUS status = Graphics->SetMode(Graphics, OriginalGraphicsMode);
        FwLog("Restore console GOP mode %u: %x", (UINTN)OriginalGraphicsMode, (UINTN)status);
    }
    FwLog("EFI diagnostics shutdown");
    if (Journal != NULL) {
        FwCommitJournal();
        Journal->Close(Journal);
        Journal = NULL;
        if (JournalFailed) {
            FwMessage(L"Could not write the application log.\r\n");
        }
    }
    if (Volume != NULL) {
        Volume->Close(Volume);
        Volume = NULL;
    }
}
