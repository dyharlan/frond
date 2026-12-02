/* Draw the voltage in centivolts as a two-centivolt-per-pixel line. */
#include <PalmOS.h>

UInt16 HwrBatteryLevel(void) SYS_TRAP(sysTrapHwrBatteryLevel);

UInt32 PilotMain(UInt16 command, MemPtr parameters, UInt16 flags) {
    EventType event;
    UInt16 voltage;
    if (command != sysAppLaunchCmdNormalLaunch) return 0;
    voltage = (HwrBatteryLevel() * 100u + 39u) / 78u;
    WinEraseWindow();
    WinDrawChars("Battery voltage", 15, 2, 2);
    if (voltage < 320) WinDrawLine(0, 30, voltage / 2, 30);
    do {
        EvtGetEvent(&event, evtWaitForever);
        SysHandleEvent(&event);
    } while (event.eType != appStopEvent);
    return 0;
}
