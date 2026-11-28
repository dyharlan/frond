#ifndef _SDL_EVENT_HANDLER_
#define _SDL_EVENT_HANDLER_

#include <SDL.h>

#include <array>
#include <atomic>
#include <functional>
#include <map>
#include <string>
#include "DeviceControls.h"
#include "Gamepad.h"
#include "HostControllers.h"
#include "Rotation.h"
#include "WindowLayout.h"
#include "SoC.h"
#include "device_configuration.h"

class SdlEventHandler {
   public:
    SdlEventHandler(SoC* soc, float scale, DisplayConfiguration& deviceDisplayConfiguration,
                    Rotation rotation, DeviceControlView controlView = {});
    virtual ~SdlEventHandler() = default;
    // With a strip profile given directly, for art whose device has no DeviceType5 yet.
    SdlEventHandler(SoC* soc, const DeviceControlProfile& controls, float scale,
                    DisplayConfiguration& deviceDisplayConfiguration, Rotation rotation, DeviceControlView controlView = {});

    // Polls SDL and handles every event; for a single thread that owns SDL and the SoC.
    void HandleEvents();
    // Handles one event on the thread that owns the SoC, when another thread polls SDL.
    void HandleEvent(const SDL_Event& event);
    // With direct capture off, the SDL thread applies WantsCapture with SDL_CaptureMouse.
    void SetDirectCapture(bool direct) { directCapture = direct; }
    bool WantsCapture() const { return capture.load(std::memory_order_relaxed); }

    DeviceKeyMask PressedButtons() const;
    // Where the analogue stick is held, for drawing; centred when let go.
    DeviceStick Stick() const { return stick; }
    // Rumbles every open game controller while on, as the guest's vibrate motor (the Zodiac's rumble).
    // Call it once a slice with the motor's state; nowUsec is host time.
    // Returns whether an open game controller can rumble.
    bool Rumble(bool on, uint64_t nowUsec);
    // When another thread pumps SDL: its controllers, which it services after each pump. Until set,
    // the handler services its own on its thread.
    void SetHostControllers(HostControllers* shared);
    bool RedrawRequested() const;
    bool QuitRequested() const;
    void ClearQuitRequested() { quitRequested = false; }
    void ClearRedrawRequested();
    // Called with the shortcut name for the keys the desktop app owns (see ShortcutKeys.h).
    void SetShortcutSink(std::function<void(const std::string&)> sink) { shortcutSink = std::move(sink); }

    // Which controller buttons press which Palm buttons; the device's defaults until set. Keys the old
    // map held and the new one doesn't are let go.
    void SetControllerMap(const ControllerMap& map);
    const ControllerMap& GetControllerMap() const { return controllerMap; }
    // The desktop app is in front: controllers drive the device even while its window, not this
    // one, has focus. Going out of front lets go of everything held, like losing focus.
    void SetAppActive(bool active);
    // Attaching or detaching the CLIÉ game controller since the last call moves the buttons the
    // controllers hold between its keys and the CLIÉ's own.
    void FollowGamepadAttach();
    // Lets go of a Zaurus Power tap once its hold is over. Call it once a loop, on the SoC's thread.
    void ServiceHolds();
    // An input replay's key (the toolbar's Power): Power shares the hold count with the keys,
    // fingers and art taps here, so overlapping presses reach the guest as one. Returns false for
    // the keys it leaves to the SoC.
    bool ReplayKey(KeyId key, bool down);
    // A new replay replaced the one that held Power: lets go of its hold.
    void ReleaseReplayKeys();

    void SetRotation(Rotation rotation);
    Rotation DrawnRotation() const { return rotation; }
    // A new set of shown controls and window scale; releases pointers and touches held on
    // the old ones. A SetLayout with the new layout follows.
    void SetView(DeviceControlView controlView, float scale);
    // Pointer positions map through the layout's offset and scale when fitted is set.
    void SetLayout(const WindowLayout& layout, bool fitted);
    // True once after the window changed size.
    bool TakeResized();
    // True while a mobile system has the app in the background.
    bool InBackground() const { return background; }

    // Only touch screens count as fingers on the device, not touchpads.
    virtual bool DirectTouch(SDL_TouchID touch) const {
        return SDL_GetTouchDeviceType(touch) == SDL_TOUCH_DEVICE_DIRECT;
    }

   private:
    void ReleasePointer();
    void HandleFinger(const SDL_TouchFingerEvent& event);
    void ReleaseFingers();
    void Capture(bool on);
    // Losing focus keeps the timed Power holds (a desktop toolbar click takes focus); going to
    // the background or quitting lets go of them too.
    void ReleaseInputs(bool keepTimedPower = false);
    void ReleaseTimedPower();
    bool OnScreen(int x, int y) const;
    SDL_Rect ScreenRect() const;
    int TabletKeyAt(int x, int y) const;
    bool MovePen(int x, int y);
    KeyId ControlAt(int x, int y, KeyId* also = nullptr) const;
    int ScreenWidth() const;
    int ScreenHeight() const;
    int RotateX(int x, int y);
    int RotateY(int x, int y);
    void MapPointer(int& x, int& y) const;
    // The stick well in window pixels, w 0 for none.
    SDL_Rect StickWell() const;
    // Sends the stick's position to the SoC when it changed: a finger or the pointer on it wins
    // over a game controller's stick, and that over the arrow keys.
    void UpdateStick();
    DeviceStick TouchStick(int x, int y) const;
    // A finger or the pointer put down on the knob holds the stick still until it moves past
    // deviceStickDragged; lifted before that it is a tap that pushes the stick in. Returns true
    // while that tap is still possible.
    bool HoldStill(bool& pending, float downX, float downY, int x, int y) const;
    void TapStickPress();
    // A click or tap on the Zaurus art's Power holds the key as the toolbar's Power does.
    bool TapZaurusPower(KeyId key);
    // Sends what the game controller holds now: its keys that changed and the stick.
    void UpdateGamepad();
    // Game controllers are opened: the Zodiac, a CLIÉ that takes the game controller, or a map with keys.
    bool ControllersWanted() const;
    // Passes ControllersWanted on and asks for a scan; with its own controllers, scans at once.
    void ScanControllers();

   private:
    SoC* soc;

    std::array<bool,512> hostKeys{};
    std::array<uint8_t,128> codeHolds{};
    std::array<bool,keyIdCount> hardKeys{};
    std::array<KeyId,512> builtInHeld{};
    std::array<unsigned,keyIdCount> builtInHolds{};
    struct Finger {
        bool active{false}, pen{false}, stick{false};
        SDL_TouchID touch{};
        SDL_FingerID id{};
        KeyId key{keyInvalid};
        // A second key held by the same finger: the pad arrow's neighbour on a diagonal.
        KeyId also{keyInvalid};
        DeviceStick position{};
        // Put down on the knob and not yet moved, in window pixels.
        bool pressPending{false};
        float downX{0}, downY{0};
    };
    std::array<Finger,16> fingers{};
    // The shown profile; one made from the device follows the view's game controller.
    const DeviceControlProfile* shownControls;
    // The profile for keys, the stick and the game controller: the device's own, even while its art is left out.
    const DeviceControlProfile* inputControls;
    bool followsDevice{false};
    // The Psion Revo: the host keyboard is its keyboard (revoHostKey), Ctrl shortcuts go to the guest.
    KeyId RevoFallback(KeyId key) const;
    bool revo{false};
    DeviceControlView controlView;
    KeyId pointerKey{keyInvalid};
    // The pointer holding the stick, and arrow keys standing in for it (up, down, left, right).
    bool pointerStick{false};
    DeviceStick pointerPosition{};
    bool pointerPressPending{false};
    float pointerDownX{0}, pointerDownY{0};
    uint8_t stickKeys{0};
    // Each game controller as last reported (by instance id), the one whose stick moved last, and
    // the keys and stick they hold on the device together. Off while the window has lost focus.
    std::map<SDL_JoystickID, PadReading> pads;
    ControllerMap controllerMap;
    GamepadDirections padDirections;
    SDL_JoystickID lastStickPad{-1};
    bool padFocused{true};
    bool appActive{false};
    bool padAttachedSeen{false};
    // The game controllers SDL has: the handler's own with one thread, else the SDL thread's.
    HostControllers ownControllers;
    HostControllers* controllers{&ownControllers};
    DeviceKeyMask padKeys{0};
    DeviceStick padStick{};
    DeviceStick stick{};
    bool penDown{false};
    // A Zaurus Power tap holds the key (one built-in hold) for zaurusPowerHoldMs of guest time from
    // powerTapAt (guest ns). An input replay's Power is another built-in hold. Losing focus keeps
    // both: they let go by themselves.
    bool powerTapHeld{false};
    uint64_t powerTapAt{0};
    // Guest time at the last ServiceHolds: going back means a reset.
    uint64_t holdsSeenAt{0};
    bool replayPower{false};
    float scale{1};
    bool redrawRequested{false};
    bool quitRequested{false};
    bool resized{false};
    bool background{false};
    bool fitted{false};
    bool directCapture{true};
    std::function<void(const std::string&)> shortcutSink;
    std::atomic<bool> capture{false};
    WindowLayout layout;

    int width;
    int height;
    Rotation rotation;

   private:
    SdlEventHandler();
    SdlEventHandler(const SdlEventHandler&);
    SdlEventHandler(SdlEventHandler&&);
    SdlEventHandler& operator=(const SdlEventHandler&);
    SdlEventHandler& operator=(SdlEventHandler&&);
};

#endif  // _SDL_EVENT_HANDLER_
