#ifndef _CLI_UARM_COMMANDS_H_
#define _CLI_UARM_COMMANDS_H_

#include <functional>
#include <string>
#include <vector>

#include "DisplayChange.h"
#include "cputil.h"
#include "MainLoop.h"
#include "InputReplay.h"
#include "Rotation.h"
#include "SdlAudioDriver.h"
#include "SdlMicrophone.h"
#include "HostCamera.h"
#include "SoC.h"
#include "SerialHostRoute.h"

class HostSerial;
class SerialModem;
class SerialPrinter;
class HostInfrared;
class UsbHostBridge;
struct PxaUart;
class HostUartPort;

namespace commands {
    struct Context {
        SoC* soc;
        MainLoop& mainLoop;
        SdlAudioDriver& audioDriver;
        Rotation rotation;
        InputReplay& replay;
        // When the input replay started, in replayClockUsec's time.
        uint64_t& replayStartedAt;
        // --emulated-time: input replay times are guest time.
        bool emulatedTime{false};
        // The replay clock at its last reading, to spot it going back.
        uint64_t replayClockLast{0};
        int screenWidth;
        int screenHeight;
        HostInfrared* infrared{nullptr};
        std::string infraredError{};
        std::string bluetoothError{};
        SdlMicrophone* microphone{nullptr};
        HostCamera* camera{nullptr};      // the Zire 72 camera's host source, never session state
        HostSerial* serial{nullptr};      // live host endpoint, never session state
        SerialHostRoute serialRoute{};
        PxaUart* serialUart{nullptr};     // TX FFUART for serial-mode changes
        HostUartPort* serialPort{nullptr};  // the board's serial port where it gives one (SoC::SerialHostPort)
        std::string serialError{};        // why the last endpoint could not open
        SerialPrinter* serialPrinter{nullptr};  // Frond Printer on serialPort in the host's place
        SerialModem* modem{nullptr};      // the modem on serialPort in the host's place (capabilities.modem)
        UsbHostBridge* usb{nullptr};      // live USB host bridge, never session state
        std::string usbError{};           // why the last USB endpoint could not open
        std::string sessionFolder{};      // machine folder, empty for a ROM start with no --work-folder
        std::string sessionPath{};        // the session file or folder loaded into sessionFolder, else empty
        // Queues a display change for the SDL thread; unset where there is no window to change.
        std::function<void(const DisplayChange&)> changeDisplay{};
        // Sets the game controller map from its text (ControllerMap.h) and gives the map now in use; unset
        // without a window.
        std::function<std::string(const std::string&)> setControllerMap{};
        // Turns the host rumble (game controllers, the window cue) off or on; unset without a window.
        std::function<void(bool)> setRumble{};
        // The desktop app is in front or not; controllers drive the device while it is, or while the
        // window has focus. Unset without a window.
        std::function<void(bool)> setAppActive{};
        // The window's native id as "x11 ID" or "win32 HWND" for the desktop app to embed, empty without one.
        std::function<std::string()> windowId{};
        // Maps a window started with --window-hidden. Unset without a window.
        std::function<void()> showWindow{};
        // The fitted device's rectangle in the window as "x y width height windowWidth windowHeight", empty without one.
        std::function<std::string()> windowLayout{};
        // The Zodiac's or the rx1950's speed over its last window: instructions per second of real time and the
        // whole figures line. 0 and empty on other devices and before the first window.
        uint64_t speedIps{0};
        // Where set (the rx1950), speedIps is the clock the guest got in Hz and this the clock it runs at.
        uint64_t speedLimitHz{0};
        std::string speedDetail{};
        // The Zodiac before its first window: speed-state gives "- MIPS" so the unit doesn't change once it has one.
        bool speedPending{false};
        bool testPalmWifi{false};
    };

    // The input replay's clock in us: guest time under --emulated-time, else host time. A reset
    // puts guest time back to its power-on value; the replay start moves back with it, so the
    // replay goes on from where it was. Wraps in unsigned arithmetic cancel out.
    inline uint64_t replayClockUsec(Context& ctx) {
        const uint64_t now = ctx.emulatedTime ? ctx.soc->GetTime() / 1000 : timestampUsec();
        if (now < ctx.replayClockLast) ctx.replayStartedAt -= ctx.replayClockLast - now;
        ctx.replayClockLast = now;
        return now;
    }

    void Register();
}  // namespace commands

#endif  // _CLI_UARM_COMMANDS_H_
