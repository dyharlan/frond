#include <PalmOS.h>

#define FLASH ((volatile UInt16 *)0x10c00000ul)
#define TARGET (0x1f0000ul / 2)
#define NEIGHBOUR (0x1efffeul / 2)

static void Unlock(void) {
    FLASH[0x555] = 0xaa;
    FLASH[0x2aa] = 0x55;
}

static void Status(const Char *label, Boolean pass, Coord y) {
    WinDrawChars(label, StrLen(label), 3, y);
    if (pass) WinDrawLine(3, y + 12, 50, y + 12);
}

static Boolean Identify(void) {
    Boolean valid;
    Unlock();
    FLASH[0x555] = 0x90;
    valid = FLASH[0] == 1 && FLASH[1] == 0x2249 && FLASH[2] == 0;
    FLASH[0x55] = 0x98;
    valid = valid && FLASH[0x10] == 'Q' && FLASH[0x11] == 'R' && FLASH[0x12] == 'Y' &&
                     FLASH[0x27] == 21 && FLASH[0x2c] == 4 && FLASH[0x39] == 30;
    FLASH[0] = 0xf0;
    valid = valid && FLASH[1] == 0x2249;
    FLASH[0] = 0xf0;
    return valid;
}

static void Program(UInt32 at, UInt16 value) {
    Unlock();
    FLASH[0x555] = 0xa0;
    FLASH[at] = value;
}

static Boolean MarkerPresent(void) {
    return FLASH[TARGET] == 0xa55a && FLASH[NEIGHBOUR] == 0x1357;
}

static Boolean ProgramTest(void) {
    UInt16 status;
    if (FLASH[TARGET] != 0xffff || FLASH[NEIGHBOUR] != 0xffff) return false;
    Program(TARGET, 0xa55a);
    Program(NEIGHBOUR, 0x1357);
    if (!MarkerPresent()) return false;
    Program(TARGET, 0xffff);
    status = FLASH[TARGET];
    FLASH[0] = 0xf0;
    return (status & 0xa0) == 0x20 && MarkerPresent();
}

static Boolean EraseTest(void) {
    if (!MarkerPresent()) return false;
    Unlock();
    FLASH[0x555] = 0x80;
    Unlock();
    FLASH[TARGET] = 0x30;
    return FLASH[TARGET] == 0xffff && FLASH[NEIGHBOUR] == 0x1357;
}

UInt32 PilotMain(UInt16 command, MemPtr parameters, UInt16 flags) {
    EventType event;
    Boolean valid;
    if (command != sysAppLaunchCmdNormalLaunch) return 0;
    WinEraseWindow();
    valid = Identify();
    Status("ID and CFI", valid, 3);
    Status("Marker saved", valid && MarkerPresent(), 23);
    Status("Tap here to program", false, 55);
    Status("Tap here to erase", false, 95);
    do {
        EvtGetEvent(&event, evtWaitForever);
        if (event.eType == penDownEvent && valid) {
            if (event.screenY >= 55 && event.screenY <= 65)
                Status("Program check", ProgramTest(), 70);
            else if (event.screenY >= 95 && event.screenY <= 105)
                Status("Erase check", EraseTest(), 110);
            else if (event.screenY >= 130 && event.screenY <= 136) {
                if (event.screenX < 50) {
                    FLASH[0x555] = 0xaa;
                } else {
                    FLASH[0] = 0xf0;
                }
            }
        } else {
            SysHandleEvent(&event);
        }
    } while (event.eType != appStopEvent);
    return 0;
}
