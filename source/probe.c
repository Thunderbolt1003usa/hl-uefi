#include "firmware.h"
#include <string.h>

#define WIDTH 800
#define HEIGHT 600
#define ESCAPE_USAGE 0x29

#if defined(_MSC_VER)
int _fltused = 0;
#endif

// The absolute function pointer gives the PE image a DIR64 relocation entry.
static EFI_STATUS (*volatile InitializeAtLoadAddress)(EFI_HANDLE, EFI_SYSTEM_TABLE *) = FwInitialize;

// The standalone probe links without libc. The HID parser uses memset.
static EFI_BOOT_SERVICES *ProbeBoot;
#pragma function(memset)
void *memset(void *destination, int value, size_t length)
{
    ProbeBoot->SetMem(destination, length, (UINT8)value);
    return destination;
}

static VOID CheckMap(VOID)
{
    EFI_FILE_PROTOCOL *map = NULL;
    EFI_FILE_PROTOCOL *volume = FwVolume();
    EFI_STATUS status = volume->Open(volume, &map, L"valve\\maps\\c0a0.bsp", EFI_FILE_MODE_READ, 0);

    if (EFI_ERROR(status)) {
        FwLog("Read-only asset check valve/maps/c0a0.bsp: %x", (UINTN)status);
        return;
    }
    UINT32 version = 0;
    UINTN size = sizeof(version);
    status = map->Read(map, &size, &version);
    FwLog("Read-only asset check valve/maps/c0a0.bsp: %x bytes=%u BSP version=%u",
        (UINTN)status, size, (UINTN)version);
    map->Close(map);
}

static EFI_STATUS DrawPattern(EFI_BOOT_SERVICES *boot)
{
    FW_PIXEL *pixels = NULL;
    EFI_STATUS status = boot->AllocatePool(EfiLoaderData, WIDTH * HEIGHT * sizeof(*pixels), (VOID **)&pixels);
    if (EFI_ERROR(status)) {
        return status;
    }
    for (UINTN y = 0; y < HEIGHT; ++y) {
        for (UINTN x = 0; x < WIDTH; ++x) {
            FW_PIXEL *pixel = &pixels[y * WIDTH + x];
            pixel->Red = (UINT8)(32 + x * 192 / WIDTH);
            pixel->Green = (UINT8)(32 + y * 168 / HEIGHT);
            pixel->Blue = (UINT8)((x / 50 + y / 50) % 2 == 0 ? 64 : 128);
            pixel->Reserved = 0;
        }
    }
    status = FwPresent(pixels, WIDTH, HEIGHT);
    boot->FreePool(pixels);
    return status;
}

EFI_STATUS EFIAPI EfiMain(EFI_HANDLE image, EFI_SYSTEM_TABLE *system)
{
    EFI_BOOT_SERVICES *boot = system->BootServices;
    EFI_EVENT timer = NULL;
    EFI_STATUS status;
    EFI_STATUS inputStatus;
    UINT8 buttons = 0;
    BOOLEAN quit = FALSE;

    ProbeBoot = boot;
    status = InitializeAtLoadAddress(image, system);
    if (EFI_ERROR(status)) {
        FwPause(3000000);
        FwShutdown();
        return status;
    }
    CheckMap();
    status = FwSelectVideo(WIDTH, HEIGHT);
    if (!EFI_ERROR(status)) {
        status = DrawPattern(boot);
    }
    FwLog("GOP test pattern present status: %x", (UINTN)status);
    if (EFI_ERROR(status)) {
        FwMessage(L"Could not draw the GOP test pattern.\r\n");
    }
    inputStatus = FwInputStart(FALSE, FALSE);
    if (EFI_ERROR(inputStatus)) {
        FwMessage(L"Some input devices are unavailable. See the log.\r\n");
    }
    FwMessage(L"Half-Life UEFI diagnostics. Try WASD and the mouse. Esc exits.\r\n");
    FwEngineLog("Buffered engine log path verified by platform probe.\r\n");

    status = boot->CreateEvent(EVT_TIMER, TPL_APPLICATION, NULL, NULL, &timer);
    if (!EFI_ERROR(status)) {
        status = boot->SetTimer(timer, TimerRelative, 60ULL * 1000 * 1000 * 10);
    }
    if (EFI_ERROR(status)) {
        FwLog("Unable to start diagnostic timeout: %x", (UINTN)status);
        if (timer != NULL) {
            boot->CloseEvent(timer);
        }
        FwShutdown();
        return status;
    }
    FwLog("Input test started");
    FwCommitJournal();
    while (!quit && boot->CheckEvent(timer) == EFI_NOT_READY) {
        FW_INPUT input;
        FwInputPoll(&input);
        for (UINTN i = 0; i < input.KeyCount; ++i) {
            FwLog("Key usage %x %a", (UINTN)input.Keys[i].Usage, input.Keys[i].Pressed ? "down" : "up");
            if (input.Keys[i].Usage == ESCAPE_USAGE && input.Keys[i].Pressed) {
                quit = TRUE;
            }
        }
        if (input.MouseX != 0 || input.MouseY != 0 || input.Wheel != 0 || input.Buttons != buttons) {
            buttons = input.Buttons;
            FwLog("Mouse delta x=%d y=%d wheel=%d buttons=%x", (INTN)input.MouseX,
                (INTN)input.MouseY, (INTN)input.Wheel, (UINTN)buttons);
        }
        if (input.LostReports) {
            FwLog("Input report queue overflow");
        }
        quit = quit || FwConsoleEscape();
        FwCommitJournal();
        FwPause(8000);
    }
    FwLog("Input test ended: %a", quit ? "Escape" : "60-second timeout");
    boot->CloseEvent(timer);
    FwShutdown();
    return EFI_SUCCESS;
}
