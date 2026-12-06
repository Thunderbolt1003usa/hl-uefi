#include <Library/BaseLib.h>
#include <Library/DevicePathLib.h>
#include <Library/ShellLib.h>
#include <Library/UefiBootServicesTableLib.h>
#include <Protocol/LoadedImage.h>
#include <errno.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "firmware.h"

#define GAME_STACK_BYTES (2 * 1024 * 1024)
#define GAME_MAX_ARGS 128

extern int Host_Main(int count, char **arguments, const char *game, int changed, void (*changeGame)(const char *));
void RunCxxInitializers(void);

static EFI_GUID LoadedImageProtocolGuid = EFI_LOADED_IMAGE_PROTOCOL_GUID;
static BASE_LIBRARY_JUMP_BUFFER ReturnFromGame;
static int EngineExitCode = 1;

static int SetDataDirectory(void)
{
    EFI_LOADED_IMAGE_PROTOCOL *loaded = NULL;
    EFI_DEVICE_PATH_PROTOCOL *path = NULL;
    CHAR16 *shellPath = NULL;
    CHAR8 directory[1024];
    UINTN i = 0, separator = 0;
    int result = -1;

    if (gEfiShellProtocol == NULL
        || EFI_ERROR(gBS->HandleProtocol(gImageHandle, &LoadedImageProtocolGuid, (VOID **)&loaded))) {
        return -1;
    }
    path = AppendDevicePath(DevicePathFromHandle(loaded->DeviceHandle), loaded->FilePath);
    if (path == NULL) {
        return -1;
    }
    shellPath = gEfiShellProtocol->GetFilePathFromDevicePath(path);
    gBS->FreePool(path);
    if (shellPath == NULL) {
        return -1;
    }
    while (shellPath[i] != 0 && shellPath[i] <= 127 && i + 1 < sizeof(directory)) {
        directory[i] = (CHAR8)shellPath[i];
        if (directory[i] == '\\' || directory[i] == '/') {
            separator = i;
        }
        ++i;
    }
    if (shellPath[i] == 0 && separator != 0) {
        if (directory[separator - 1] == ':') {
            ++separator;
        }
        directory[separator] = 0;
        result = chdir(directory);
        FwLog("Game directory %a: chdir %d", directory, (INTN)result);
    }
    gBS->FreePool(shellPath);
    return result;
}

typedef struct {
    int Count;
    char *Values[GAME_MAX_ARGS];
} GAME_ARGUMENTS;

static void ProbeGameData(void)
{
    struct stat info = {0};
    if (stat("valve/liblist.gam", &info) == 0) {
        FwLog("Found valve/liblist.gam (%u bytes)", (UINTN)info.st_size);
    } else {
        FwLog("Cannot read valve/liblist.gam: errno %d", (INTN)errno);
    }
}

static VOID EFIAPI RunGame(VOID *context, VOID *unused)
{
    GAME_ARGUMENTS *arguments = context;
    (void)unused;
    RunCxxInitializers();
    ProbeGameData();
    FwLog("Starting Xash3D FWGS");
    EngineExitCode = Host_Main(arguments->Count, arguments->Values, "valve", 0, NULL);
    LongJump(&ReturnFromGame, 1);
}

int main(int argc, char **argv)
{
    static char *const defaults[] = {
        "halflife.efi", "-ref", "soft", "-dev", "2", "-nosound", "-nointro", "-noavi",
        "+net_graph", "3", "+con_notifytime", "0"
    };
    GAME_ARGUMENTS arguments = {0};
    VOID *stack = NULL;
    char oldDirectory[1024];
    BOOLEAN oldDirectoryKnown = getcwd(oldDirectory, sizeof(oldDirectory)) != NULL;

    if (EFI_ERROR(FwInitialize(gImageHandle, gST))) {
        FwShutdown();
        return 1;
    }
    if (SetDataDirectory() == 0) {
        stack = FwAllocate(GAME_STACK_BYTES);
    }
    if (stack != NULL) {
        UINTN stackTop = ((UINTN)stack + GAME_STACK_BYTES) & ~(UINTN)15;
        for (UINTN i = 0; i < sizeof(defaults) / sizeof(defaults[0]); ++i) {
            arguments.Values[arguments.Count++] = defaults[i];
        }
        for (int i = 1; i < argc && arguments.Count < GAME_MAX_ARGS - 1; ++i) {
            arguments.Values[arguments.Count++] = argv[i];
        }
        gBS->SetWatchdogTimer(0, 0, 0, NULL);
        if (SetJump(&ReturnFromGame) == 0) {
            SwitchStack(RunGame, &arguments, NULL, (VOID *)stackTop);
        }
        FwFree(stack);
    } else {
        FwLog("Unable to open the game directory or allocate the game stack");
        FwMessage(L"Could not start Half-Life. See logs next to halflife.efi.\r\n");
    }
    if (oldDirectoryKnown) {
        chdir(oldDirectory);
    }
    FwLog("Xash3D FWGS exit status %d", (INTN)EngineExitCode);
    FwShutdown();
    return EngineExitCode;
}
