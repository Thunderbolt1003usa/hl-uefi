#ifndef HALFLIFE_FIRMWARE_H
#define HALFLIFE_FIRMWARE_H

#include <Uefi.h>
#include <Protocol/GraphicsOutput.h>
#include <Protocol/SimpleFileSystem.h>
#include "firmware_platform.h"

EFI_STATUS FwInitialize(EFI_HANDLE image, EFI_SYSTEM_TABLE *system);
VOID FwShutdown(VOID);
UINT64 FwMilliseconds(VOID);
VOID FwMessage(CONST CHAR16 *text);
EFI_FILE_PROTOCOL *FwVolume(VOID);
BOOLEAN FwConsoleEscape(VOID);

#endif
