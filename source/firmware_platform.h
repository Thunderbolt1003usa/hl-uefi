#ifndef HALFLIFE_UEFI_PLATFORM_H
#define HALFLIFE_UEFI_PLATFORM_H

typedef unsigned long long FW_WORD;
#define FW_ERROR(status) (((status) & (1ULL << 63)) != 0)

typedef struct {
    unsigned char Usage;
    unsigned char Pressed;
} FW_KEY;

typedef struct {
    FW_KEY Keys[64];
    unsigned int KeyCount;
    int MouseX;
    int MouseY;
    int Wheel;
    unsigned char Buttons;
    unsigned char LostReports;
} FW_INPUT;

typedef struct {
    unsigned char Blue, Green, Red, Reserved;
} FW_PIXEL;

#ifdef __cplusplus
extern "C" {
#endif

void FwPause(FW_WORD microseconds);
double FwSeconds(void);
void FwLog(const char *format, ...);
void FwEngineLog(const char *message);
void FwCommitJournal(void);
void *FwAllocate(FW_WORD bytes);
void FwFree(void *memory);
FW_WORD FwSelectVideo(unsigned int desiredWidth, unsigned int desiredHeight);
FW_WORD FwPresent(FW_PIXEL *pixels, FW_WORD width, FW_WORD height);
FW_WORD FwInputStart(unsigned char firmwareOnly, unsigned char forceReportMode);
unsigned char FwInputPending(void);
void FwInputPoll(FW_INPUT *input);
unsigned char FwReadConsoleKey(unsigned short *scanCode, unsigned short *character);

#ifdef __cplusplus
}
#endif

#endif
