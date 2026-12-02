#ifndef _SDL_REDERER_
#define _SDL_REDERER_

#include <SDL.h>

#include <cstdint>

#include "RenderThread.h"
#include "DeviceControls.h"
#include "Rotation.h"
#include "WindowLayout.h"
#include "SoC.h"
#include "device_configuration.h"

class SdlRenderer {
   public:
    SdlRenderer(SDL_Window* window, SoC* soc, float scale, DisplayConfiguration& displayConfiguration,
                Rotation rotation, bool smoothLcd = false, WindowFit fit = WindowFit::none,
                uint32_t background = 0, DeviceControlView controlView = {});
    ~SdlRenderer();

    // Draws the SoC's pending frame on the calling thread, which owns the SoC.
    void Draw(bool forceRedraw, DeviceKeyMask buttons = 0, DeviceStick stick = {});
    // Draws a frame handed over from the guest thread; never touches the SoC. frame is a
    // whole LCD frame, or null to keep the last one; only its dirty rows are uploaded.
    void Render(const uint32_t* frame, uint32_t firstDirtyLine, uint32_t lastDirtyLine, bool lcdEnabled,
                DeviceKeyMask buttons, DeviceStick stick = {});
    // Saves the unrotated LCD frame as PNG. With the LCD off, or before the first frame,
    // it saves a black frame of the same size and sets blank.
    bool SaveFramebuffer(const char* path, bool& blank);
    // Where the device sits in the window, in window coordinates.
    const WindowLayout& Layout() const { return layout; }
    // False when SDL couldn't make the renderer, e.g. with no surface yet. Drawing then
    // does nothing.
    bool Valid() const { return renderer != nullptr; }
    // The target textures were lost (SDL_RENDER_TARGETS_RESET): paint the controls again on the next draw.
    void RepaintControls() { controlsPainted = sidebarPainted = false; }

   private:
    void DrawSilkscreen();
    void ClearWindow();
    SDL_Rect ScreenRect() const;
    void DrawZaurus(DeviceKeyMask buttons, bool changed);
    // The Revo lid and keyboard, under the LCD frame. chargeLight lights the red charge light.
    void DrawRevo(DeviceKeyMask buttons, bool changed, bool chargeLight);
    void DrawSidebar(const DeviceControlProfile& controls, int screenWidth, int screenHeight, DeviceKeyMask buttons,
                     DeviceStick stick, bool changed);
    // Sets the target the device is drawn on (deviceTexture, or the window) and its scale.
    void DrawOnDevice();
    // Copies deviceTexture into its place in the window, presents, and goes back to drawing on the device.
    void Present();

   private:
    SDL_Window* window{nullptr};
    SDL_Renderer* renderer{nullptr};

    SDL_Texture* frameTexture{nullptr};
    SDL_Texture* intermediateTexture{nullptr};
    SDL_Texture* silkscreenTexture{nullptr};
    SDL_Texture* controlsTexture{nullptr};
    bool controlsPainted{false};
    SDL_Texture* sidebarTexture{nullptr};
    int sidebarWidth{0}, sidebarHeight{0};
    bool sidebarPainted{false};
    // A fitted window draws the device on this texture at its output size and copies it to devicePlace,
    // in output pixels. The fitted layout doesn't rely on a viewport, as SDL3 (under sdl2-compat) scales
    // the viewport's origin by the render scale and SDL2 doesn't.
    SDL_Texture* deviceTexture{nullptr};
    SDL_Rect devicePlace{};
    float deviceScaleX{1}, deviceScaleY{1};

    bool frameTextureValid{false};
    bool lcdEnabled{true};

    DrawGate gate;
    DeviceKeyMask pressedButtons{0};
    DeviceStick shownStick{};

    SoC* soc{nullptr};
    DeviceType5 deviceType;
    // The frame comes as the panel is wired and the GPU turns it into frameTexture (the Zodiac).
    const bool quarterTurn;

    const float scale;
    float artworkScale{1};
    Rotation rotation;
    DisplayConfiguration displayConfiguration;
    WindowFit fit;
    WindowLayout layout;
    uint32_t background;
    const DeviceControlView controlView;

   private:
    SdlRenderer();
    SdlRenderer(const SdlRenderer&);
    SdlRenderer(SdlRenderer&&);
    SdlRenderer& operator=(const SdlRenderer&);
    SdlRenderer& operator=(SdlRenderer&&);
};

#endif  // _SDL_REDERER_
