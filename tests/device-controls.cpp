// Exercise real SDL pointer events against the production hardware-key path.
#include <algorithm>
#include <cassert>
#include <cstdlib>
#include <cstdio>
#include <cstring>
#include <vector>
#include <initializer_list>
#include <cmath>
#include <tuple>
#include <fstream>
#include "InputReplay.h"
#include <utility>
#include <SDL.h>
#include "SdlEventHandler.h"
#include "SdlRenderer.h"
#include "DisplayChange.h"
#include "WindowScale.h"
#include "ZaurusSwivel.h"
#include "BuiltInKeyboardMapping.h"
#include <bitset>
#include <string_view>
#include "zodiac_input.h"
#include "guest_orientation.h"
#include "zodiac_panel.h"
#include <SDL_image.h>
// Synthetic finger events come from a touch id SDL doesn't know, so count them as a touch screen.
struct TouchInput : SdlEventHandler {
    using SdlEventHandler::SdlEventHandler;
    bool DirectTouch(SDL_TouchID) const override { return true; }
};
class Guest : public SoC {
 public:
    explicit Guest(DeviceType5 device=deviceTypeTX) : device(device) {
        displayConfiguration=square() ? DisplayConfiguration{320,320,120,144} : DisplayConfiguration{320,480,0,160};
    }
    DeviceType5 device;
    // The E2 and Zire 72 have a 320x320 LCD over a 120-row silkscreen.
    bool square() const {return device==deviceTypeE2 || device==deviceTypeZire72;}
    DisplayConfiguration display() const {return displayConfiguration;}
    void setDisplay(DisplayConfiguration c) {displayConfiguration=c;}
    bool attached=false;
    bool powerSupported=true;
    bool PowerButtonSupported() const override {return powerSupported;}
    // The Revo's touch panel runs past its LCD, as SocRevo's.
    bool PenPanel(int& left,int& top,int& right,int& bottom) const override {
        if(device!=deviceTypePsionRevo)return false;
        left=-46;top=-18;right=512;bottom=210;return true;
    }
    void expect(std::initializer_list<std::pair<KeyId,bool>> expected) {
        assert(keyEventQueue->GetSize()==expected.size());
        for(auto [key,down]:expected) {auto e=keyEventQueue->Pop();assert(e.key==key && e.keyDown==down);}
    }
    void noPen() {assert(penEventQueue->GetSize()==0);}
    void pen(bool down,int x=0,int y=0) {
        assert(penEventQueue->GetSize()==1);auto e=penEventQueue->Pop();
        assert(e.penDown==down);if(down) { if(e.x!=x || e.y!=y)std::fprintf(stderr,"pen got %d,%d expected %d,%d\n",e.x,e.y,x,y);assert(e.x==x && e.y==y); }
    }
    // One pen event of either position, inside the native LCD.
    void penInside(bool down) {
        assert(penEventQueue->GetSize()==1);auto e=penEventQueue->Pop();
        assert(e.penDown==down);
        if(down) assert(e.x>=0 && e.y>=0 && e.x<int(displayConfiguration.width) && e.y<int(displayConfiguration.height));
    }
    std::vector<std::pair<uint8_t,bool>> events;
    bool KeyboardAttached() const override {return attached;}
    bool KeyboardKey(uint8_t code,bool down) override {events.emplace_back(code,down);return true;}
    void ReleaseKeyboard() override {events.emplace_back(0,false);}
    uint64_t Run(uint64_t,uint64_t) override{return 0;}
    bool RunToPaceSyscall(uint16_t,uint64_t,uint64_t) override{return false;}
    bool ExecuteInjected(uint64_t,uint64_t) override{return false;}
    bool Save() override{return true;}
    bool Load(size_t,void*) override{return true;}
    void DumpMMU() override{}
    void JamKey(KeyId,uint32_t) override{}
    uint64_t GetTime() override{return 0;}
    std::vector<uint32_t> frame;
    uint32_t* GetPendingFrame(uint32_t& first,uint32_t& last) override {
        if(frame.empty())return nullptr;
        first=0;last=displayConfiguration.height-1;return frame.data();
    }
    void ResetPendingFrame() override{}
    DeviceType5 GetDeviceType() override{return device;}
    DisplayMode GetDisplayMode() override{return square() ? DisplayMode::mode_320x320 : DisplayMode::mode_320x480;}
    void SuspendTimerInterrupts(bool) override{}
    bool LcdEnabled() override{return true;}
 protected:
    void OnSetFramebufferDirty() override{}
    bool OnSleep() override{return false;}
    void OnWakeup() override{}
    void OnSetAudioQueue(AudioQueue*) override{}
    void OnSetPcmOutputEnabled() override{}
    void OnSetPcmSuspended() override{}
    void OnSdInsert() override{}
    void OnSdRemount() override{}
    void OnSdEject() override{}
};

static void mouse(Uint32 type,int x,int y) {
    SDL_Event e{};e.type=type;
    if(type==SDL_MOUSEMOTION) {e.motion.x=x;e.motion.y=y;}
    else {e.button.button=SDL_BUTTON_LEFT;e.button.x=x;e.button.y=y;}
    assert(SDL_PushEvent(&e)==1);
}
static void key(SDL_Keycode key,bool down) {
    SDL_Event e{};e.type=down?SDL_KEYDOWN:SDL_KEYUP;e.key.keysym.sym=key;
    e.key.keysym.scancode=SDL_GetScancodeFromKey(key);assert(SDL_PushEvent(&e)==1);
}
static void window(Uint8 event) {
    SDL_Event e{};e.type=SDL_WINDOWEVENT;e.window.event=event;assert(SDL_PushEvent(&e)==1);
}
// Window pixel for a guest point: the inverse of SdlEventHandler's rotation, at the pixel's centre.
static std::pair<int,int> windowPoint(Rotation rotation,float scale,int w,int h,int gx,int gy) {
    const int x=gx*scale+scale/2,y=gy*scale+scale/2;
    switch(rotation) {
        case Rotation::landscape_90: return {y,scale*w-1-x};
        case Rotation::portrait_180: return {scale*w-1-x,scale*h-1-y};
        case Rotation::landscape_270: return {scale*h-1-y,x};
        default: return {x,y};
    }
}
static SDL_Color readPixel(SDL_Surface* s,int x,int y) {
    SDL_Color c;const auto p=reinterpret_cast<Uint32*>(static_cast<Uint8*>(s->pixels)+y*s->pitch)[x];
    SDL_GetRGB(p,s->format,&c.r,&c.g,&c.b);return c;
}
static int brightness(SDL_Color c) {return c.r+c.g+c.b;}
// The E2 silkscreen is drawn on the ROM's own rectangles, and taps on it reach the guest there.
// The window's silkscreen at every scale and rotation: the art drawn where a click sends the pen,
// for every button and down to the last digitizer row. The Zire 72's ROM rectangles are checked
// in artSilkscreen.
static void silkscreen(DeviceType5 device) {
    const bool e2=device==deviceTypeE2;
    const auto& silk=deviceSilkscreen(device);
    assert(silk.count==8 && silk.width==320 && silk.height==120);
    assert(!deviceSilkscreen(deviceTypeTX).count && !deviceSilkscreen(deviceTypePV).count);
    // 'aslk' 19000 in the E2 NOR, in Palm OS coordinates; the art uses them doubled from row 320.
    const std::pair<SilkscreenIcon,SDL_Rect> rom[]={
        {SilkscreenIcon::home,{0,164,23,28}},{SilkscreenIcon::menu,{0,194,23,28}},
        {SilkscreenIcon::favorites,{137,164,23,28}},{SilkscreenIcon::find,{137,194,23,28}},
        {SilkscreenIcon::clock,{25,164,11,19}},{SilkscreenIcon::brightness,{125,164,11,19}},
        {SilkscreenIcon::letters,{25,210,18,20}},{SilkscreenIcon::numbers,{118,210,18,20}}};
    for(auto [icon,r]:rom) {
        if(!e2)break;
        size_t found=0;
        for(size_t i=0;i<silk.count;++i)if(silk.buttons[i].icon==icon) {
            const auto& b=silk.buttons[i].bounds;++found;
            assert(b.x==r.x*2 && b.y==r.y*2-320 && b.w==r.w*2 && b.h==r.h*2);
        }
        assert(found==1);
    }
    auto same=[](SDL_Rect a,SDL_Rect b) {return a.x==b.x && a.y==b.y && a.w==b.w && a.h==b.h;};
    if(e2)assert(same(silk.letters,{27*2,162*2-320,62*2,56*2}) && same(silk.numbers,{89*2,162*2-320,44*2,56*2}));
    // Every button has reachable rows, and its drawn mark sits inside them.
    for(size_t i=0;i<silk.count;++i)assert(silk.buttons[i].bounds.y+16<=120);
    const auto& controls=deviceControls(device);
    for(float scale:{1.f,1.25f,1.5f,1.75f,2.f}) {
        // Unrotated reference art at this scale.
        auto* ref=SDL_CreateRGBSurfaceWithFormat(0,320*scale,120*scale,32,SDL_PIXELFORMAT_RGBA32);
        auto* refRenderer=SDL_CreateSoftwareRenderer(ref);assert(ref && refRenderer);
        auto* art=createDeviceSilkscreen(refRenderer,silk,scale);assert(art);
        SDL_RenderCopy(refRenderer,art,nullptr,nullptr);SDL_DestroyTexture(art);
        auto at=[&](float x,float y) {return readPixel(ref,int(x*scale),int(y*scale));};
        // Exact thin-line appearance samples apply at integral scales.
        if(scale==1 || scale==2) {
            // Home, Menu, Favorites and Find are light discs inside their reachable rectangle on the dark panel.
            for(size_t i=0;i<4;++i) {
                const auto& b=silk.buttons[i];const int h=std::min(b.bounds.y+b.bounds.h,120)-b.bounds.y;
                const float cx=b.bounds.x+b.bounds.w*0.5f,cy=b.bounds.y+h*0.5f,R=std::min(b.bounds.w,h)*0.5f-4;
                assert(cy-R-1.5f>b.bounds.y && cy+R+1.5f<b.bounds.y+h);
                const int panel=brightness(at(b.bounds.x+1.5f,b.bounds.y+1.5f));
                assert(panel<300 && brightness(at(cx,cy-R-1.5f))<panel+12 && brightness(at(cx,cy+R+1.5f))<panel+12);
                assert(brightness(at(cx,cy-R+1.5f))>panel+180 && brightness(at(cx-R+1.5f,cy))>panel+180);
            }
            // Lines between the columns and Graffiti areas; the letter/number split shows as ticks only.
            const int panel=brightness(at(120,60));
            // ABC and 123 are printed inside the reachable part of their ROM areas.
            for(size_t i=6;i<8;++i) {
                const auto& b=silk.buttons[i].bounds;int ink=0;
                for(int y=b.y;y<std::min(b.y+b.h,120);++y)for(int x=b.x;x<b.x+b.w;++x)ink+=brightness(at(x+0.5f,y+0.5f))>panel+150;
                assert(ink>20);
            }
            for(float x:{48.f,273.f})assert(brightness(at(x,60))>panel+120 && brightness(at(x+2,60))<panel+12);
            for(float y:{4.f,116.f})assert(brightness(at(silk.numbers.x,y))>panel+120);
            assert(brightness(at(silk.numbers.x,60))<panel+12);
        }
        for(auto rotation:{Rotation::portrait_0,Rotation::landscape_90,Rotation::portrait_180,Rotation::landscape_270}) {
            Guest guest(device);DisplayConfiguration display=guest.display();
            const bool landscape=rotation==Rotation::landscape_90 || rotation==Rotation::landscape_270;
            const int width=landscape?440:320,height=landscape?320:440;
            auto* window=SDL_CreateWindow("e2",0,0,width*scale,(height+controls.height)*scale,0);assert(window);
            {
                SdlRenderer renderer(window,&guest,scale,display,rotation);
                renderer.Draw(true,0);
                auto* shot=SDL_CreateRGBSurfaceWithFormat(0,width*scale,(height+controls.height)*scale,32,SDL_PIXELFORMAT_RGBA32);
                assert(SDL_RenderReadPixels(SDL_GetRenderer(window),nullptr,SDL_PIXELFORMAT_RGBA32,shot->pixels,shot->pitch)==0);
                TouchInput input(&guest,scale,display,rotation);
                for(size_t i=0;i<silk.count;++i) {
                    const auto& b=silk.buttons[i].bounds;const int h=std::min(b.y+b.h,120)-b.y;
                    for(auto [px,py]:{std::pair<int,int>{b.x+b.w/2,b.y+h/2},{b.x+2,b.y+2},{b.x+b.w-3,b.y+2},
                                      {b.x+2,b.y+h-3},{b.x+b.w-3,b.y+h-3}}) {
                        // The window shows the art for the guest point a click there sends.
                        const auto [wx,wy]=windowPoint(rotation,scale,320,440,px,320+py);
                        const auto drawn=readPixel(shot,wx,wy),expected=readPixel(ref,px*scale+scale/2,py*scale+scale/2);
                        assert(std::abs(drawn.r-expected.r)<=2 && std::abs(drawn.g-expected.g)<=2 && std::abs(drawn.b-expected.b)<=2);
                    }
                    const auto [wx,wy]=windowPoint(rotation,scale,320,440,b.x+b.w/2,320+b.y+h/2);
                    mouse(SDL_MOUSEBUTTONDOWN,wx,wy);input.HandleEvents();guest.pen(true,b.x+b.w/2,320+b.y+h/2);guest.expect({});
                    mouse(SDL_MOUSEBUTTONUP,wx,wy);input.HandleEvents();guest.pen(false);guest.expect({});
                }
                // Graffiti strokes pass through too, down to the last digitizer row.
                for(auto [px,py]:{std::pair<int,int>{silk.letters.x+20,silk.letters.y+50},{silk.numbers.x+40,silk.numbers.y+60},{160,119}}) {
                    const auto [wx,wy]=windowPoint(rotation,scale,320,440,px,320+py);
                    mouse(SDL_MOUSEBUTTONDOWN,wx,wy);input.HandleEvents();guest.pen(true,px,320+py);guest.expect({});
                    mouse(SDL_MOUSEBUTTONUP,wx,wy);input.HandleEvents();guest.pen(false);
                }
                SDL_FreeSurface(shot);
            }
            SDL_DestroyWindow(window);
        }
        SDL_DestroyRenderer(refRenderer);SDL_FreeSurface(ref);
    }
}

static void exercise(DeviceType5 device) {
    const auto& profile=deviceControls(device);
    for(auto rotation:{Rotation::portrait_0,Rotation::landscape_90,Rotation::portrait_180,Rotation::landscape_270})
    for(float scale:{1.f,1.25f,1.5f,1.75f,2.f}) {
        Guest guest(device);DisplayConfiguration display=guest.display();
        TouchInput input(&guest,scale,display,rotation);
        const int screenWidth=display.width,screenHeight=display.height+display.graffitiHeight;
        const bool landscape=rotation==Rotation::landscape_90 || rotation==Rotation::landscape_270;
        const int width=landscape?screenHeight:screenWidth,height=landscape?screenWidth:screenHeight;
        const auto& nav=profile.navigator;
        const int left=(width-profile.width)/2+nav.x,top=height+nav.y;
        const int nx=left+nav.w/2,ny=top+nav.h/2;
        // The whole rounded five-way ring is clickable, split along its diagonals around the select pill.
        assert(deviceControlAt(profile,width,height,left+2,ny)==keyIdLeft);
        assert(deviceControlAt(profile,width,height,left+nav.w-3,ny+4)==keyIdRight);
        assert(deviceControlAt(profile,width,height,nx+10,top+2)==keyIdUp);
        assert(deviceControlAt(profile,width,height,nx-10,top+nav.h-3)==keyIdDown);
        assert(deviceControlAt(profile,width,height,left+14,top+7)==keyIdUp);
        assert(deviceControlAt(profile,width,height,left+8,top+12)==keyIdLeft);
        assert(deviceControlAt(profile,width,height,nx,ny)==keyIdSelect);
        assert(deviceControlAt(profile,width,height,nx+profile.select.w/2-2,ny)==keyIdSelect);
        assert(deviceControlAt(profile,width,height,nx,ny-profile.select.h/2-3)==keyIdUp);
        assert(deviceControlAt(profile,width,height,nx-profile.select.w/2-3,ny)==keyIdLeft);
        // Rounded corners and the gaps between controls are not buttons.
        assert(deviceControlAt(profile,width,height,left+1,top+1)==keyInvalid);
        assert(deviceControlAt(profile,width,height,left+nav.w-2,top+nav.h-2)==keyInvalid);
        assert(deviceControlAt(profile,width,height,left-3,ny)==keyInvalid);
        assert(deviceControlAt(profile,width,height,nx,top+nav.h+1)==keyInvalid);
        for(int k=0;k<4;++k) {
            const auto& r=profile.buttons[k].bounds;const int x0=(width-profile.width)/2+r.x;
            // Rounded app keys: the corners and the gap above are outside.
            assert(deviceControlAt(profile,width,height,x0+1,height+r.y+1)==keyInvalid);
            assert(deviceControlAt(profile,width,height,x0+1,height+r.y+r.h/2)==profile.buttons[k].key);
            assert(deviceControlAt(profile,width,height,x0+r.w/2,height+r.y-2)==keyInvalid);
            // E2 app keys sit on one straight line through the five-way's centre.
            if(device==deviceTypeE2)assert(r.y==profile.buttons[0].bounds.y && r.h==profile.buttons[0].bounds.h &&
                                           r.y*2+r.h==nav.y*2+nav.h);
        }
        const auto pocket=deviceButtonRect(profile,profile.buttons[0],width,height);
        assert(deviceControlAt(profile,width,height,pocket.x,pocket.y)==keyInvalid);
        assert(deviceControlAt(profile,width,height,pocket.x+pocket.w,pocket.y+pocket.h/2)==keyInvalid);
        for(size_t i=0;i<profile.count;++i) {
            const auto& b=profile.buttons[i];auto r=deviceButtonRect(profile,b,width,height);
            const int x=(r.x+r.w/2)*scale,y=(r.y+r.h/2)*scale;
            mouse(SDL_MOUSEBUTTONDOWN,x,y);input.HandleEvents();guest.expect({{b.key,true}});guest.noPen();
            assert(input.PressedButtons()==(1u<<b.key));
            mouse(SDL_MOUSEBUTTONUP,x,y);input.HandleEvents();guest.expect({{b.key,false}});guest.noPen();assert(!input.PressedButtons());
            // Dragging out cancels the hold, even without a mouse-up in the window.
            mouse(SDL_MOUSEBUTTONDOWN,x,y);input.HandleEvents();guest.expect({{b.key,true}});
            mouse(SDL_MOUSEMOTION,-1,y);input.HandleEvents();guest.expect({{b.key,false}});
            mouse(SDL_MOUSEBUTTONUP,-1,y);input.HandleEvents();guest.expect({});guest.noPen();
        }
        mouse(SDL_MOUSEBUTTONDOWN,0,height*scale+1);mouse(SDL_MOUSEBUTTONUP,0,height*scale+1);
        input.HandleEvents();guest.expect({});guest.noPen();
        // Rotated screen coordinates remain separate from the new strip.
        mouse(SDL_MOUSEBUTTONDOWN,0,0);input.HandleEvents();
        guest.pen(true,rotation==Rotation::landscape_90 || rotation==Rotation::portrait_180?screenWidth-1:0,
                       rotation==Rotation::portrait_180 || rotation==Rotation::landscape_270?screenHeight-1:0);
        mouse(SDL_MOUSEMOTION,0,height*scale+1);input.HandleEvents();guest.pen(false);guest.expect({});
        const auto home=deviceButtonRect(profile,profile.buttons[0],width,height);
        int x=(home.x+10)*scale,y=(home.y+10)*scale;
        // Host hardware shortcuts work without attaching the Palm keyboard.
        for (auto [host, palm] : {std::pair<SDL_Keycode,KeyId>{SDLK_LEFT,keyIdLeft},
                {SDLK_RIGHT,keyIdRight}, {SDLK_UP,keyIdUp}, {SDLK_DOWN,keyIdDown},
                {SDLK_RETURN,keyIdSelect}, {SDLK_F1,keyIdHard1}, {SDLK_F2,keyIdHard2},
                {SDLK_F3,keyIdHard3}, {SDLK_F4,keyIdHard4}, {SDLK_F5,keyIdVoice}, {SDLK_ESCAPE,keyIdPower}}) {
            if (palm == keyIdPower && device == deviceTypeFrankenE2) {
                key(host,true); key(host,false); input.HandleEvents(); guest.expect({});
                continue;
            }
            key(host,true); input.HandleEvents(); guest.expect({{palm,true}});
            key(host,false); input.HandleEvents(); guest.expect({{palm,false}});
        }
        // The keyboard and pointer can hold the same key without releasing one another.
        key(SDLK_F1,true);mouse(SDL_MOUSEBUTTONDOWN,x,y);input.HandleEvents();guest.expect({{keyIdHard1,true}});
        mouse(SDL_MOUSEBUTTONUP,x,y);input.HandleEvents();guest.expect({});assert(input.PressedButtons()&(1u<<keyIdHard1));
        key(SDLK_F1,false);input.HandleEvents();guest.expect({{keyIdHard1,false}});
        mouse(SDL_MOUSEBUTTONDOWN,x,y);key(SDLK_F1,true);input.HandleEvents();guest.expect({{keyIdHard1,true}});
        key(SDLK_F1,false);input.HandleEvents();guest.expect({});assert(input.PressedButtons()&(1u<<keyIdHard1));
        // Independent held keys allow hardware button chords.
        key(SDLK_UP,true);input.HandleEvents();guest.expect({{keyIdUp,true}});
        window(SDL_WINDOWEVENT_FOCUS_LOST);input.HandleEvents();guest.expect({{keyIdHard1,false},{keyIdUp,false}});assert(!input.PressedButtons());
        mouse(SDL_MOUSEBUTTONUP,x,y);key(SDLK_UP,false);input.HandleEvents();guest.expect({});
        mouse(SDL_MOUSEBUTTONDOWN,x,y);input.HandleEvents();guest.expect({{keyIdHard1,true}});
        input.SetRotation(Rotation::portrait_0);guest.expect({{keyIdHard1,false}});assert(!input.PressedButtons());
        input.SetRotation(rotation);
        guest.attached=true;guest.events.clear();
        mouse(SDL_MOUSEBUTTONDOWN,x,y);input.HandleEvents();guest.expect({{keyIdHard1,true}});
        assert(guest.events.empty()); // Physical controls bypass the optional infrared accessory.
        window(SDL_WINDOWEVENT_LEAVE);input.HandleEvents();guest.expect({{keyIdHard1,false}});
        guest.attached=false;
        mouse(SDL_MOUSEBUTTONDOWN,x,y);input.HandleEvents();guest.expect({{keyIdHard1,true}});
        SDL_Event quit{};quit.type=SDL_QUIT;assert(SDL_PushEvent(&quit)==1);input.HandleEvents();
        guest.expect({{keyIdHard1,false}});assert(input.QuitRequested() && !input.PressedButtons());
        // Vector drawing uses the same profile as hit testing at each scale/orientation.
        auto* surface=SDL_CreateRGBSurfaceWithFormat(0,width*scale,(height+profile.height)*scale,32,SDL_PIXELFORMAT_RGBA32);
        assert(surface);auto* renderer=SDL_CreateSoftwareRenderer(surface);assert(renderer);
        SDL_SetRenderDrawColor(renderer,255,255,255,255);SDL_RenderClear(renderer);
        drawDeviceControls(renderer,profile,width,height,scale,0);
        auto pixel=[&](int xx,int yy){return reinterpret_cast<Uint32*>(static_cast<Uint8*>(surface->pixels)+yy*surface->pitch)[xx];};
        auto idle=pixel((home.x+5)*scale,(home.y+home.h/2)*scale);
        drawDeviceControls(renderer,profile,width,height,scale,1u<<keyIdHard1);
        assert(idle!=pixel((home.x+5)*scale,(home.y+home.h/2)*scale));
        // Each five-way part darkens where it is hit.
        for(auto [part,px,py]:{std::tuple<KeyId,int,int>{keyIdUp,nx,top+4},{keyIdDown,nx,top+nav.h-4},
                {keyIdLeft,left+4,ny},{keyIdRight,left+nav.w-4,ny},{keyIdSelect,nx,ny}}) {
            assert(deviceControlAt(profile,width,height,px,py)==part);
            drawDeviceControls(renderer,profile,width,height,scale,0);
            const auto before=pixel(px*scale,py*scale);
            drawDeviceControls(renderer,profile,width,height,scale,1u<<part);
            const auto after=pixel(px*scale,py*scale);
            Uint8 r0,g0,b0,r1,g1,b1;
            SDL_GetRGB(before,surface->format,&r0,&g0,&b0);SDL_GetRGB(after,surface->format,&r1,&g1,&b1);
            assert(r1+g1+b1<r0+g0+b0);
        }
        assert(pixel(0,0)==SDL_MapRGBA(surface->format,255,255,255,255));
        SDL_DestroyRenderer(renderer);SDL_FreeSurface(surface);
    }
}

// Zire 72 and m515 art: no board yet, so hit areas, pressed drawing and silkscreens are checked
// through the shared helpers on their own screen sizes.
static void artDevice(DeviceArt art) {
    const auto& p=deviceControls(art);
    const bool zire=art==DeviceArt::zire72;
    // Screen width and height in LCD pixels, silkscreen included.
    const int width=zire ? 320 : 160,height=zire ? 440 : 220,u=p.unit;
    assert(p.width==320 && u==(zire ? 1 : 2) && deviceControlsHeight(p)*u==p.height);
    assert(p.count==(zire ? 9u : 6u));
    const std::pair<DeviceArt,DeviceControlStyle> styles[]={
        {DeviceArt::zire72,DeviceControlStyle::zire72},{DeviceArt::m515,DeviceControlStyle::m515},
        {DeviceArt::m500,DeviceControlStyle::m500},{DeviceArt::c500,DeviceControlStyle::c500},
        {DeviceArt::m505,DeviceControlStyle::m505},{DeviceArt::m520,DeviceControlStyle::m520}};
    size_t styled=0;
    for(auto [a,style]:styles)if(a==art) {assert(p.style==style);++styled;}
    assert(styled==1);
    for(int k=0;k<4;++k)assert(p.buttons[k].key==KeyId(keyIdHard1+k));
    // Strip units to the screen point whose centre lands there.
    auto at=[&](float x,float y) {
        return deviceControlAt(p,width,height,int(std::floor(x/u)),height+int(std::floor(y/u)));
    };
    for(size_t i=0;i<p.count;++i) {
        const auto& b=p.buttons[i];
        const auto r=deviceButtonRect(p,b,width,height);
        assert(r.x>=0 && r.x+r.w<=width && r.y>=height && r.y+r.h<=height+deviceControlsHeight(p));
        // Each key hits at its centre, in strip units and through its screen rectangle.
        assert(at(b.bounds.x+b.bounds.w*0.5f,b.bounds.y+b.bounds.h*0.5f)==b.key);
        assert(deviceControlAt(p,width,height,r.x+r.w/2,r.y+r.h/2)==b.key);
        if(deviceNavigatorButton(p,b))continue;
        // Pills and round keys: their corners are outside, their ends inside.
        const auto& k=b.bounds;
        assert(at(k.x+1,k.y+1)==keyInvalid && at(k.x+k.w-2,k.y+k.h-2)==keyInvalid);
        assert(at(k.x+2,k.y+k.h*0.5f)==b.key && at(k.x+k.w-3,k.y+k.h*0.5f)==b.key);
        assert(at(k.x+k.w*0.5f,k.y-2)==keyInvalid && at(k.x+k.w*0.5f,k.y+k.h+1)==keyInvalid);
    }
    if(zire) {
        // Calendar over Contacts on the left, Camera (hard4) over Music (hard3) on the right.
        const auto& b=p.buttons;
        assert(b[0].bounds.x==b[1].bounds.x && b[0].bounds.y<b[1].bounds.y && b[2].bounds.x==b[3].bounds.x);
        assert(b[3].bounds.y<b[2].bounds.y && b[3].icon==DeviceControlIcon::media && b[2].icon==DeviceControlIcon::music);
        assert(b[1].bounds.x+b[1].bounds.w<p.navigator.x && b[2].bounds.x>p.navigator.x+p.navigator.w);
        // Gaps between the stacked pills and between the pills and the five-way.
        assert(at(50,(b[0].bounds.y+b[0].bounds.h+b[1].bounds.y)*0.5f)==keyInvalid);
        assert(at(270,(b[3].bounds.y+b[3].bounds.h+b[2].bounds.y)*0.5f)==keyInvalid);
        assert(at((b[0].bounds.x+b[0].bounds.w+p.navigator.x)*0.5f,52)==keyInvalid);
        assert(at((b[2].bounds.x+p.navigator.x+p.navigator.w)*0.5f,52)==keyInvalid);
        // Five-way: a rounded square split on its diagonals round a rounded-rectangle select key.
        const auto& n=p.navigator;const auto& s=p.select;
        const float cx=n.x+n.w*0.5f,cy=n.y+n.h*0.5f;
        assert(p.selectCorner>0 && p.selectCorner<s.h*0.5f);
        assert(at(cx,cy)==keyIdSelect && at(s.x+3.5f,s.y+3.5f)==keyIdSelect);
        // A pill select would leave this corner to the ring.
        assert(deviceRoundedDistance(s,s.h*0.5f,s.x+3.5f,s.y+3.5f)>1);
        assert(at(s.x-3,s.y-3)!=keyIdSelect && at(s.x-3,s.y-3)!=keyInvalid);
        assert(at(cx,n.y+2)==keyIdUp && at(cx,n.y+n.h-3)==keyIdDown);
        assert(at(n.x+2,cy)==keyIdLeft && at(n.x+n.w-3,cy)==keyIdRight);
        assert(at(cx,s.y-3)==keyIdUp && at(s.x-3,cy)==keyIdLeft && at(s.x+s.w+2,cy)==keyIdRight && at(cx,s.y+s.h+2)==keyIdDown);
        assert(at(n.x+1,n.y+1)==keyInvalid && at(n.x+n.w-2,n.y+n.h-2)==keyInvalid);
        assert(at(cx,n.y-2)==keyInvalid && at(n.x-2,cy)==keyInvalid);
    } else {
        // m515: no five-way; the scroll keys are round and stacked, with a gap between them.
        assert(p.navigator.w==0);
        const auto& up=p.buttons[4].bounds;const auto& dn=p.buttons[5].bounds;
        assert(p.buttons[4].key==keyIdUp && p.buttons[5].key==keyIdDown && up.x==dn.x && up.y+up.h<=dn.y);
        assert(at(up.x+up.w*0.5f,(up.y+up.h+dn.y)*0.5f)==keyInvalid);
        assert(at(up.x+up.w*0.5f,up.y+3)==keyIdUp && at(dn.x+dn.w*0.5f,dn.y+dn.h-3)==keyIdDown);
        // Gaps between the app keys and the scroll keys.
        for(int k=0;k<3;++k) {
            const auto& a=p.buttons[k].bounds;const auto& b=p.buttons[k+1].bounds;
            if(k==1)continue;
            assert(at((a.x+a.w+b.x)*0.5f,a.y+a.h*0.5f)==keyInvalid);
        }
        assert(at((p.buttons[1].bounds.x+p.buttons[1].bounds.w+up.x)*0.5f,40)==keyInvalid);
        assert(at((up.x+up.w+p.buttons[2].bounds.x)*0.5f,40)==keyInvalid);
        // The outer keys sit higher, as on the device.
        assert(p.buttons[0].bounds.y<p.buttons[1].bounds.y && p.buttons[3].bounds.y<p.buttons[2].bounds.y);
        // The scroll housing, 5 units round the keys, has the same gap above, under the
        // 4-unit bezel edge, as below.
        const int above=(up.y-5)-4,below=p.height-(dn.y+dn.h+5);
        assert(above>=2 && std::abs(above-below)<=1);
    }
    // Every key has a visible pressed state, at 1x and 2x.
    for(float scale:{1.f,2.f}) {
        const int sh=deviceControlsHeight(p);
        auto* surface=SDL_CreateRGBSurfaceWithFormat(0,int(width*scale),int(sh*scale),32,SDL_PIXELFORMAT_RGBA32);
        auto* renderer=SDL_CreateSoftwareRenderer(surface);assert(surface && renderer);
        auto sum=[&](float x,float y) {
            const auto c=readPixel(surface,int(x/u*scale),int(y/u*scale));return brightness(c);
        };
        for(size_t i=0;i<p.count;++i) {
            const auto& b=p.buttons[i].bounds;
            // A spot on the key away from its icon.
            float x=b.x+b.w*0.5f,y=b.y+b.h*0.5f;
            if(!deviceNavigatorButton(p,p.buttons[i]) && p.buttons[i].key!=keyIdUp && p.buttons[i].key!=keyIdDown)
                x=b.x+b.w*(zire ? 0.2f : 0.5f),y=b.y+b.h*(zire ? 0.5f : 0.75f);
            drawDeviceControls(renderer,p,width,0,scale,0);
            const int idle=sum(x,y);
            drawDeviceControls(renderer,p,width,0,scale,1u<<p.buttons[i].key);
            const int held=sum(x,y);
            if(held>=idle-12)std::fprintf(stderr,"key %d at %g,%g: idle %d held %d\n",p.buttons[i].key,x,y,idle,held);
            assert(held<idle-12);
        }
        SDL_DestroyRenderer(renderer);SDL_FreeSurface(surface);
    }
}

static void artSilkscreen(DeviceArt art) {
    const auto& silk=deviceSilkscreen(art);
    const bool zire=art==DeviceArt::zire72;
    assert(silk.count==8 && silk.width==320 && silk.height==120 && silk.unit==(zire ? 1 : 2));
    // ROM tables in Palm OS coordinates (Zire 72 NOR 'aslk' 19000, m515 'silk' 10002, m500 and
    // c500 'silk' 10000 with contrast in place of brightness, m505 and m520 'silk' 10000 with
    // Calc, Find and 123 3 points further left), doubled from the top of the silkscreen and kept
    // to the panel's width.
    const auto corner=art==DeviceArt::m515 ? SilkscreenIcon::brightness : SilkscreenIcon::contrast;
    const int left=art==DeviceArt::m505 || art==DeviceArt::m520 ? 3 : 0;
    const int top=160;
    const std::pair<SilkscreenIcon,SDL_Rect> zireRom[]={
        {SilkscreenIcon::home,{0,162,23,28}},{SilkscreenIcon::menu,{0,192,23,28}},
        {SilkscreenIcon::favorites,{138,164,27,28}},{SilkscreenIcon::find,{138,192,27,28}},
        {SilkscreenIcon::clock,{23,162,11,19}},{SilkscreenIcon::brightness,{121,162,16,19}},
        {SilkscreenIcon::letters,{23,206,18,20}},{SilkscreenIcon::numbers,{115,206,23,20}}};
    const std::pair<SilkscreenIcon,SDL_Rect> m515Rom[]={
        {SilkscreenIcon::home,{-3,163,24,27}},{SilkscreenIcon::menu,{-3,191,24,28}},
        {SilkscreenIcon::calc,{140-left,163,22,30}},{SilkscreenIcon::find,{140-left,191,22,38}},
        {SilkscreenIcon::clock,{22,163,11,19}},{corner,{127,163,11,19}},
        {SilkscreenIcon::letters,{22,206,14,23}},{SilkscreenIcon::numbers,{124-left,204,15,25}}};
    for(auto [icon,r]:zire ? std::vector(std::begin(zireRom),std::end(zireRom)) : std::vector(std::begin(m515Rom),std::end(m515Rom))) {
        size_t found=0;
        for(size_t i=0;i<silk.count;++i)if(silk.buttons[i].icon==icon) {
            const auto& b=silk.buttons[i].bounds;++found;
            const int x0=std::max(0,r.x*2),x1=std::min(320,(r.x+r.w)*2);
            assert(b.x==x0 && b.w==x1-x0 && b.y==r.y*2-top*2 && b.h==r.h*2);
        }
        assert(found==1);
    }
    auto same=[](SDL_Rect a,SDL_Rect b) {return a.x==b.x && a.y==b.y && a.w==b.w && a.h==b.h;};
    if(zire)assert(same(silk.letters,{54,4,124,132}) && same(silk.numbers,{178,4,88,132}));
    else assert(same(silk.letters,{54,8,124,112}) && same(silk.numbers,{178,8,88,112}));
    for(float scale:{1.f,2.f}) {
        // The texture covers the LCD's silkscreen rows: 120 on the Zire 72, 60 on the m515.
        const int w=int(320*scale/silk.unit),h=int(120*scale/silk.unit);
        auto* s=SDL_CreateRGBSurfaceWithFormat(0,w,h,32,SDL_PIXELFORMAT_RGBA32);
        auto* r=SDL_CreateSoftwareRenderer(s);assert(s && r);
        auto* t=createDeviceSilkscreen(r,silk,scale);assert(t);
        int tw,th;SDL_QueryTexture(t,nullptr,nullptr,&tw,&th);assert(tw==w && th==h);
        SDL_RenderCopy(r,t,nullptr,nullptr);SDL_DestroyTexture(t);
        auto at=[&](float x,float y) {return brightness(readPixel(s,int(x*scale/silk.unit),int(y*scale/silk.unit)));};
        // Discs are lighter than the panel round their glyphs; the m500 and c500 print the
        // other way round, dark discs and lines on a light panel.
        const int panel=at(120,60);
        const bool light=art==DeviceArt::m500 || art==DeviceArt::c500;
        assert(silk.style==(light ? SilkscreenStyle::m500 : zire ? SilkscreenStyle::zire72 : SilkscreenStyle::m515));
        auto marked=[&](float x,float y) {return light ? at(x,y)<panel-150 : at(x,y)>panel+150;};
        if(light)assert(panel>450);
        for(size_t i=0;i<4;++i) {
            const auto& b=silk.buttons[i].bounds;const int bh=std::min(b.y+b.h,120)-b.y;
            const float cx=b.x+b.w*0.5f,cy=b.y+bh*0.5f,R=std::min(b.w,bh)*0.5f-(zire ? 4 : 2);
            assert(cx-R>=0 && cx+R<=320 && cy-R>=0 && cy+R<=120);
            assert(marked(cx,cy-R+2.5f) && marked(cx-R+2.5f,cy));
        }
        if(zire) {
            // Full-height lines close the side columns; the split is ticks only.
            for(float x:{48.5f,273.5f})assert(at(x,60)>panel+150);
            assert(at(178.5f,4)>panel+150 && at(178.5f,60)<panel+12);
        } else {
            // One rounded box with a triangle at each end of the split.
            assert(marked(160,3.5f) && marked(160,116.5f) && marked(49.5f,60) && marked(271.5f,60));
            assert(marked(178,5) && marked(178,115) && std::abs(at(178,60)-panel)<16);
        }
        SDL_DestroyRenderer(r);SDL_FreeSurface(s);
    }
}

// Palm IIIx: no board yet either. Four round app keys, a peanut scroll rocker split at its waist
// and a teal power key at the far left, under a 160-wide screen.
static void iiixArt(DeviceArt art) {
    const auto& p=deviceControls(art);
    const int width=160,height=220,u=2;
    assert(p.width==320 && p.height==88 && p.unit==u && deviceControlsHeight(p)==44);
    assert(p.count==7 && p.navigator.w==0);
    assert(p.style==(art==DeviceArt::iiie ? DeviceControlStyle::iiie : art==DeviceArt::iiixe ? DeviceControlStyle::iiixe
                     : art==DeviceArt::iii ? DeviceControlStyle::iii : DeviceControlStyle::iiix));
    const KeyId keys[]={keyIdHard1,keyIdHard2,keyIdHard3,keyIdHard4,keyIdUp,keyIdDown,keyIdPower};
    for(size_t i=0;i<p.count;++i)assert(p.buttons[i].key==keys[i]);
    auto at=[&](float x,float y) {
        return deviceControlAt(p,width,height,int(std::floor(x/u)),height+int(std::floor(y/u)));
    };
    for(size_t i=0;i<p.count;++i) {
        const auto& b=p.buttons[i];const auto& k=b.bounds;
        const auto r=deviceButtonRect(p,b,width,height);
        assert(r.x>=0 && r.x+r.w<=width && r.y>=height && r.y+r.h<=height+deviceControlsHeight(p));
        assert(at(k.x+k.w*0.5f,k.y+k.h*0.5f)==b.key);
        assert(deviceControlAt(p,width,height,r.x+r.w/2,r.y+r.h/2)==b.key);
        // Rounded corners miss; the middles of the sides hit. Power's corners are too small to miss.
        if(b.key!=keyIdPower)assert(at(k.x+1,k.y+1)==keyInvalid && at(k.x+k.w-2,k.y+k.h-2)==keyInvalid);
        assert(at(k.x+2,k.y+k.h*0.5f)==b.key && at(k.x+k.w-3,k.y+k.h*0.5f)==b.key);
        if(b.key!=keyIdDown)assert(at(k.x+k.w*0.5f,k.y-2)==keyInvalid);
        if(b.key!=keyIdUp)assert(at(k.x+k.w*0.5f,k.y+k.h+1)==keyInvalid);
    }
    const auto* b=p.buttons;
    // App keys left to right, the outer ones level or a hair higher, with gaps between them.
    for(int k=1;k<4;++k)assert(b[k].bounds.x>b[k-1].bounds.x+b[k-1].bounds.w);
    assert(b[0].bounds.y<=b[1].bounds.y && b[1].bounds.y-b[0].bounds.y<=2 && b[3].bounds.y==b[0].bounds.y && b[2].bounds.y==b[1].bounds.y);
    assert(at((b[0].bounds.x+b[0].bounds.w+b[1].bounds.x)*0.5f,46)==keyInvalid);
    assert(at((b[2].bounds.x+b[2].bounds.w+b[3].bounds.x)*0.5f,46)==keyInvalid);
    // The rocker: up above its waist, down below, no gap, and gaps to the keys either side.
    const auto& up=b[4].bounds;const auto& dn=b[5].bounds;
    assert(up.x==dn.x && up.y+up.h==dn.y && b[1].bounds.x+b[1].bounds.w<up.x && up.x+up.w<b[2].bounds.x);
    assert(at(160,dn.y-2)==keyIdUp && at(160,dn.y+1)==keyIdDown && at(152,dn.y-2)==keyIdUp && at(167,dn.y+1)==keyIdDown);
    assert(at(160,up.y+3)==keyIdUp && at(160,dn.y+dn.h-3)==keyIdDown);
    // The split row hits across the drawn waist, off centre too.
    for(float x:{153.f,155.f,165.f,167.f})assert(at(x,dn.y)==keyIdUp || at(x,dn.y)==keyIdDown);
    assert(at((b[1].bounds.x+b[1].bounds.w+up.x)*0.5f,44)==keyInvalid);
    assert(at((up.x+up.w+b[2].bounds.x)*0.5f,44)==keyInvalid);
    // Power: a small rounded rectangle at the left edge, apart from Date Book.
    const auto& pw=b[6].bounds;
    assert(b[6].corner>0 && b[6].corner<pw.w*0.5f && pw.x+pw.w<b[0].bounds.x);
    assert(at(pw.x+1.5f,pw.y+3.5f)==keyIdPower && at(pw.x+pw.w-2,pw.y+pw.h-3)==keyIdPower);
    assert(at((pw.x+pw.w+b[0].bounds.x)*0.5f,pw.y+pw.h*0.5f)==keyInvalid);
    assert(at(0.5f,pw.y+pw.h*0.5f)==keyInvalid && at(pw.x+pw.w*0.5f,pw.y-2)==keyInvalid);
    // Every key, power included, has a visible pressed state at 2x and 4x.
    for(float scale:{2.f,4.f}) {
        auto* surface=SDL_CreateRGBSurfaceWithFormat(0,int(width*scale),int(44*scale),32,SDL_PIXELFORMAT_RGBA32);
        auto* renderer=SDL_CreateSoftwareRenderer(surface);assert(surface && renderer);
        auto sum=[&](float x,float y) {return brightness(readPixel(surface,int(x/u*scale),int(y/u*scale)));};
        for(size_t i=0;i<p.count;++i) {
            const auto& k=b[i].bounds;
            // A spot away from the icon: low on the app keys and power, the middle of a lobe.
            float x=k.x+k.w*0.5f,y=k.y+k.h*(i<4 ? 0.85f : i==6 ? 0.8f : 0.5f);
            drawDeviceControls(renderer,p,width,0,scale,0);
            const int idle=sum(x,y);
            drawDeviceControls(renderer,p,width,0,scale,1u<<b[i].key);
            const int held=sum(x,y);
            if(held>=idle-12)std::fprintf(stderr,"IIIx key %d at %g,%g: idle %d held %d\n",b[i].key,x,y,idle,held);
            assert(held<idle-12);
        }
        // Holding one lobe of the rocker leaves the other lobe alone.
        for(int lobe=0;lobe<2;++lobe) {
            const float x=160,y=lobe ? up.y+15.5f : dn.y+dn.h-15.5f;
            drawDeviceControls(renderer,p,width,0,scale,0);
            const auto idle=readPixel(surface,int(x/u*scale),int(y/u*scale));
            drawDeviceControls(renderer,p,width,0,scale,1u<<(lobe ? keyIdDown : keyIdUp));
            const auto held=readPixel(surface,int(x/u*scale),int(y/u*scale));
            assert(idle.r==held.r && idle.g==held.g && idle.b==held.b);
        }
        SDL_DestroyRenderer(renderer);SDL_FreeSurface(surface);
    }

    // Silkscreen: the ROM's System 'silk' 10000, doubled from row 160.
    const auto& silk=deviceSilkscreen(art);
    const bool palmIII=art==DeviceArt::iii;
    assert(silk.count==6 && silk.width==320 && silk.height==120 && silk.unit==2);
    assert(silk.style==(palmIII ? SilkscreenStyle::iii : SilkscreenStyle::iiix));
    const std::pair<SilkscreenIcon,SDL_Rect> rom[]={
        {SilkscreenIcon::home,{0,164,27,28}},{SilkscreenIcon::menu,{0,192,27,28}},
        {SilkscreenIcon::calc,{133,164,27,28}},{SilkscreenIcon::find,{133,192,27,28}},
        {SilkscreenIcon::letters,{27,206,18,14}},{SilkscreenIcon::numbers,{115,206,18,14}}};
    for(auto [icon,r]:rom) {
        size_t found=0;
        for(size_t i=0;i<silk.count;++i)if(silk.buttons[i].icon==icon) {
            const auto& sb=silk.buttons[i].bounds;++found;
            assert(sb.x==r.x*2 && sb.w==r.w*2 && sb.y==(r.y-160)*2 && sb.h==r.h*2);
        }
        assert(found==1);
    }
    auto same=[](SDL_Rect a,SDL_Rect c) {return a.x==c.x && a.y==c.y && a.w==c.w && a.h==c.h;};
    assert(same(silk.letters,{54,8,124,112}) && same(silk.numbers,{178,8,88,112}));
    for(float scale:{2.f,4.f}) {
        const int w=int(160*scale),h=int(60*scale);
        auto* s=SDL_CreateRGBSurfaceWithFormat(0,w,h,32,SDL_PIXELFORMAT_RGBA32);
        auto* r=SDL_CreateSoftwareRenderer(s);assert(s && r);
        auto* t=createDeviceSilkscreen(r,silk,scale);assert(t);
        int tw,th;SDL_QueryTexture(t,nullptr,nullptr,&tw,&th);assert(tw==w && th==h);
        SDL_RenderCopy(r,t,nullptr,nullptr);SDL_DestroyTexture(t);
        auto pt=[&](float x,float y) {return brightness(readPixel(s,int(x*scale/2),int(y*scale/2)));};
        // Pale speckled panel; dark discs round light glyphs. The Palm III's are smaller, set a
        // little high, with a dark label under each.
        const int panel=pt(120,60);
        assert(panel>400);
        if(palmIII) {
            const auto c=readPixel(s,int(120*scale/2),int(60*scale/2));
            assert(c.g>c.r+30 && c.b>c.r+15);
        }
        for(size_t i=0;i<4;++i) {
            const auto& sb=silk.buttons[i].bounds;
            const float cx=sb.x+sb.w*0.5f,cy=sb.y+sb.h*0.5f-(palmIII ? 2.5f : 0),R=palmIII ? 17 : std::min(sb.w,sb.h)*0.5f-6;
            assert(cx-R>=0 && cx+R<=320 && cy-R>=0 && cy+R<=120);
            assert(pt(cx,cy-R+2.5f)<panel-200 && pt(cx-R+2.5f,cy)<panel-200);
            if(palmIII) {
                // Panel just outside the disc, then ink somewhere in the label band below it.
                assert(std::abs(pt(cx,cy-R-1.5f)-panel)<60);
                int darkest=panel;
                for(float x=cx-6;x<=cx+6;x+=0.5f)for(float y=cy+R+2;y<=cy+R+6;y+=0.5f)darkest=std::min(darkest,pt(x,y));
                assert(darkest<panel-150);
            }
        }
        // One rounded box inside the Graffiti areas, with a dark triangle at each end of the split.
        assert(pt(160,3.5f)<panel-200 && pt(160,116.5f)<panel-200 && pt(61.5f,60)<panel-200 && pt(258.5f,60)<panel-200);
        assert(pt(178,5)<panel-200 && pt(178,115)<panel-200 && std::abs(pt(178,60)-panel)<40);
        assert(std::abs(pt(52,60)-panel)<40 && std::abs(pt(268,60)-panel)<40);
        SDL_DestroyRenderer(r);SDL_FreeSurface(s);
    }
}

// Palm m125: no board yet. Four round app keys in pockets, the outer ones higher, and two scroll
// keys stacked in one well, under a 160-wide screen.
static void m125Art(DeviceArt art) {
    const auto& p=deviceControls(art);
    const int width=160,height=220,u=2;
    assert(p.width==320 && p.height==88 && p.unit==u && deviceControlsHeight(p)==44);
    assert(p.count==6 && p.navigator.w==0);
    assert(p.style==(art==DeviceArt::m100 ? DeviceControlStyle::m100 : art==DeviceArt::m105 ? DeviceControlStyle::m105
                     : art==DeviceArt::m130 ? DeviceControlStyle::m130 : DeviceControlStyle::m125));
    const KeyId keys[]={keyIdHard1,keyIdHard2,keyIdHard3,keyIdHard4,keyIdUp,keyIdDown};
    for(size_t i=0;i<p.count;++i)assert(p.buttons[i].key==keys[i]);
    auto at=[&](float x,float y) {
        return deviceControlAt(p,width,height,int(std::floor(x/u)),height+int(std::floor(y/u)));
    };
    for(size_t i=0;i<p.count;++i) {
        const auto& b=p.buttons[i];const auto& k=b.bounds;
        const auto r=deviceButtonRect(p,b,width,height);
        assert(r.x>=0 && r.x+r.w<=width && r.y>=height && r.y+r.h<=height+deviceControlsHeight(p));
        assert(at(k.x+k.w*0.5f,k.y+k.h*0.5f)==b.key);
        assert(deviceControlAt(p,width,height,r.x+r.w/2,r.y+r.h/2)==b.key);
        // Rounded corners miss; the middles of the sides hit; above and below miss.
        assert(at(k.x+1,k.y+1)==keyInvalid && at(k.x+k.w-2,k.y+k.h-2)==keyInvalid);
        assert(at(k.x+2,k.y+k.h*0.5f)==b.key && at(k.x+k.w-3,k.y+k.h*0.5f)==b.key);
        assert(at(k.x+k.w*0.5f,k.y-2)==keyInvalid && at(k.x+k.w*0.5f,k.y+k.h+1)==keyInvalid);
    }
    const auto* b=p.buttons;
    // App keys left to right, the outer ones higher, with gaps between them.
    for(int k=1;k<4;++k)assert(b[k].bounds.x>b[k-1].bounds.x+b[k-1].bounds.w);
    assert(b[0].bounds.y<b[1].bounds.y && b[3].bounds.y<b[2].bounds.y);
    assert(at((b[0].bounds.x+b[0].bounds.w+b[1].bounds.x)*0.5f,50)==keyInvalid);
    assert(at((b[2].bounds.x+b[2].bounds.w+b[3].bounds.x)*0.5f,50)==keyInvalid);
    // Scroll keys: up over down with a gap between them, and gaps to the keys either side.
    const auto& up=b[4].bounds;const auto& dn=b[5].bounds;
    assert(up.x==dn.x && up.y+up.h<dn.y && b[1].bounds.x+b[1].bounds.w<up.x && up.x+up.w<b[2].bounds.x);
    assert(at(160,(up.y+up.h+dn.y)*0.5f)==keyInvalid);
    assert(at(160,up.y+3)==keyIdUp && at(160,dn.y+dn.h-3)==keyIdDown);
    assert(at((b[1].bounds.x+b[1].bounds.w+up.x)*0.5f,50)==keyInvalid);
    assert(at((up.x+up.w+b[2].bounds.x)*0.5f,50)==keyInvalid);
    // Every key has a visible pressed state at 1x, 2x and 4x, and holding one scroll key leaves the other alone.
    for(float scale:{1.f,2.f,4.f}) {
        auto* surface=SDL_CreateRGBSurfaceWithFormat(0,int(width*scale),int(44*scale),32,SDL_PIXELFORMAT_RGBA32);
        auto* renderer=SDL_CreateSoftwareRenderer(surface);assert(surface && renderer);
        auto sum=[&](float x,float y) {return brightness(readPixel(surface,int(x/u*scale),int(y/u*scale)));};
        for(size_t i=0;i<p.count;++i) {
            const auto& k=b[i].bounds;
            // A spot on the key away from its icon or dimple.
            float x=k.x+k.w*0.5f,y=k.y+k.h*(i<4 ? 0.72f : i==4 ? 0.25f : 0.75f);
            drawDeviceControls(renderer,p,width,0,scale,0);
            const int idle=sum(x,y);
            drawDeviceControls(renderer,p,width,0,scale,deviceKeyBit(b[i].key));
            const int held=sum(x,y);
            if(held>=idle-12)std::fprintf(stderr,"m125 key %d at %g,%g: idle %d held %d\n",b[i].key,x,y,idle,held);
            assert(held<idle-12);
        }
        for(int key=0;key<2;++key) {
            const auto& k=key ? up : dn;
            const float x=k.x+k.w*0.5f,y=k.y+k.h*0.5f;
            drawDeviceControls(renderer,p,width,0,scale,0);
            const auto idle=readPixel(surface,int(x/u*scale),int(y/u*scale));
            drawDeviceControls(renderer,p,width,0,scale,deviceKeyBit(key ? keyIdDown : keyIdUp));
            const auto held=readPixel(surface,int(x/u*scale),int(y/u*scale));
            assert(idle.r==held.r && idle.g==held.g && idle.b==held.b);
        }
        SDL_DestroyRenderer(renderer);SDL_FreeSurface(surface);
    }

    // Silkscreen: 'silk' 10000 of the ROM's DeviceResources, doubled from row 160 and kept to the panel.
    // The m100, m105 and m130 ROMs' own tables have the same rectangles.
    const auto& silk=deviceSilkscreen(art);
    assert(silk.count==8 && silk.width==320 && silk.height==120 && silk.unit==2 && silk.style==SilkscreenStyle::m125);
    const std::pair<SilkscreenIcon,SDL_Rect> rom[]={
        {SilkscreenIcon::home,{-3,163,24,27}},{SilkscreenIcon::menu,{-3,191,24,28}},
        {SilkscreenIcon::calc,{137,163,22,30}},{SilkscreenIcon::find,{137,191,22,38}},
        {SilkscreenIcon::clock,{22,163,11,19}},{SilkscreenIcon::contrast,{127,163,11,19}},
        {SilkscreenIcon::letters,{22,206,14,23}},{SilkscreenIcon::numbers,{121,204,15,25}}};
    for(auto [icon,r]:rom) {
        size_t found=0;
        for(size_t i=0;i<silk.count;++i)if(silk.buttons[i].icon==icon) {
            const auto& sb=silk.buttons[i].bounds;++found;
            const int x0=std::max(0,r.x*2),x1=std::min(320,(r.x+r.w)*2);
            assert(sb.x==x0 && sb.w==x1-x0 && sb.y==(r.y-160)*2 && sb.h==r.h*2);
        }
        assert(found==1);
    }
    auto same=[](SDL_Rect a,SDL_Rect c) {return a.x==c.x && a.y==c.y && a.w==c.w && a.h==c.h;};
    assert(same(silk.letters,{54,8,124,112}) && same(silk.numbers,{178,8,88,112}));
    for(float scale:{1.f,2.f,4.f}) {
        const int w=int(160*scale),h=int(60*scale);
        auto* s=SDL_CreateRGBSurfaceWithFormat(0,w,h,32,SDL_PIXELFORMAT_RGBA32);
        auto* r=SDL_CreateSoftwareRenderer(s);assert(s && r);
        auto* t=createDeviceSilkscreen(r,silk,scale);assert(t);
        int tw,th;SDL_QueryTexture(t,nullptr,nullptr,&tw,&th);assert(tw==w && th==h);
        SDL_RenderCopy(r,t,nullptr,nullptr);SDL_DestroyTexture(t);
        auto pt=[&](float x,float y) {return brightness(readPixel(s,int(x*scale/2),int(y*scale/2)));};
        // Pale panel; dark discs round light glyphs.
        const int panel=pt(120,60);
        assert(panel>400);
        for(size_t i=0;i<4;++i) {
            const auto& sb=silk.buttons[i].bounds;const int bh=std::min(sb.y+sb.h,120)-sb.y;
            const float cx=sb.x+sb.w*0.5f,cy=sb.y+bh*0.5f,R=std::min(sb.w,bh)*0.5f-2;
            assert(cx-R>=0 && cx+R<=320 && cy-R>=0 && cy+R<=120);
            assert(pt(cx,cy-R+2.5f)<panel-200 && pt(cx-R+2.5f,cy)<panel-200);
        }
        // One rounded box with a dark triangle at each end of the split, and a filled right half
        // on the contrast glyph in its top right corner.
        assert(pt(160,3.5f)<panel-200 && pt(160,116.5f)<panel-200 && pt(49.5f,60)<panel-200 && pt(271.5f,60)<panel-200);
        assert(pt(178,5)<panel-200 && pt(178,115)<panel-200 && std::abs(pt(178,60)-panel)<40);
        if(scale>1)assert(pt(262+2,12)<panel-200 && std::abs(pt(262-2.5f,12)-panel)<60);
        SDL_DestroyRenderer(r);SDL_FreeSurface(s);
    }
}

// Palm V and Vx: four small black oval keys in thin collars, the outer ones higher, round one
// narrow, tall rocker split at its waist and about as wide as a key, under a 160-wide screen.
static void vArt(DeviceArt art) {
    const auto& p=deviceControls(art);
    const int width=160,height=220,u=2;
    assert(p.width==320 && p.height==96 && p.unit==u && deviceControlsHeight(p)==48);
    assert(p.count==6 && p.navigator.w==0 && p.style==(art==DeviceArt::vx ? DeviceControlStyle::vx : DeviceControlStyle::v));
    const KeyId keys[]={keyIdHard1,keyIdHard2,keyIdHard3,keyIdHard4,keyIdUp,keyIdDown};
    for(size_t i=0;i<p.count;++i)assert(p.buttons[i].key==keys[i]);
    auto at=[&](float x,float y) {
        return deviceControlAt(p,width,height,int(std::floor(x/u)),height+int(std::floor(y/u)));
    };
    const auto* b=p.buttons;
    for(size_t i=0;i<p.count;++i) {
        const auto& k=b[i].bounds;
        const auto r=deviceButtonRect(p,b[i],width,height);
        assert(r.x>=0 && r.x+r.w<=width && r.y>=height && r.y+r.h<=height+deviceControlsHeight(p));
        assert(at(k.x+k.w*0.5f,k.y+k.h*0.5f)==b[i].key);
        assert(deviceControlAt(p,width,height,r.x+r.w/2,r.y+r.h/2)==b[i].key);
        assert(at(k.x+2,k.y+k.h*0.5f)==b[i].key && at(k.x+k.w-3,k.y+k.h*0.5f)==b[i].key);
        if(i<4)assert(at(k.x+1,k.y+1)==keyInvalid && at(k.x+k.w-2,k.y+k.h-2)==keyInvalid);
        if(b[i].key!=keyIdDown)assert(at(k.x+k.w*0.5f,k.y-2)==keyInvalid);
        if(b[i].key!=keyIdUp)assert(at(k.x+k.w*0.5f,k.y+k.h+1)==keyInvalid);
    }
    // App keys left to right, wider than tall, the outer ones higher, with gaps between them and
    // the rocker.
    for(int k=1;k<4;++k)assert(b[k].bounds.x>b[k-1].bounds.x+b[k-1].bounds.w);
    for(int k=0;k<4;++k)assert(b[k].bounds.w>b[k].bounds.h && b[k].bounds.w<=40);
    assert(b[0].bounds.y<b[1].bounds.y && b[3].bounds.y<b[2].bounds.y);
    assert(b[4].shape.w<=b[0].bounds.w && b[4].shape.h>=2*b[0].bounds.h);
    assert(at((b[0].bounds.x+b[0].bounds.w+b[1].bounds.x)*0.5f,50)==keyInvalid);
    assert(at((b[2].bounds.x+b[2].bounds.w+b[3].bounds.x)*0.5f,50)==keyInvalid);
    // Rocker: up above the split, down below it, no gap; its rounded ends miss at the corners.
    const auto& up=b[4].bounds;const auto& dn=b[5].bounds;
    assert(up.x==dn.x && up.y+up.h==dn.y && b[4].shape.h==up.h+dn.h && b[1].bounds.x+b[1].bounds.w<up.x && up.x+up.w<b[2].bounds.x);
    assert(at(160,dn.y-1)==keyIdUp && at(160,dn.y+1)==keyIdDown && at(up.x+2,dn.y-1)==keyIdUp && at(up.x+up.w-3,dn.y+1)==keyIdDown);
    assert(at(up.x+1,up.y+1)==keyInvalid && at(dn.x+dn.w-2,dn.y+dn.h-2)==keyInvalid);
    assert(at((b[1].bounds.x+b[1].bounds.w+up.x)*0.5f,48)==keyInvalid && at((up.x+up.w+b[2].bounds.x)*0.5f,48)==keyInvalid);
    for(float scale:{1.f,2.f,4.f}) {
        auto* surface=SDL_CreateRGBSurfaceWithFormat(0,int(width*scale),int(48*scale),32,SDL_PIXELFORMAT_RGBA32);
        auto* renderer=SDL_CreateSoftwareRenderer(surface);assert(surface && renderer);
        auto sum=[&](float x,float y) {return brightness(readPixel(surface,int(x/u*scale),int(y/u*scale)));};
        // Every key has a visible pressed state, on the key away from its icon.
        for(size_t i=0;i<p.count;++i) {
            const auto& k=b[i].bounds;
            const float x=k.x+k.w*0.5f,y=k.y+k.h*(i<4 ? 0.72f : 0.5f);
            drawDeviceControls(renderer,p,width,0,scale,0);
            const int idle=sum(x,y);
            drawDeviceControls(renderer,p,width,0,scale,deviceKeyBit(b[i].key));
            const int held=sum(x,y);
            if(held>=idle-12)std::fprintf(stderr,"V key %d at %g,%g: idle %d held %d\n",b[i].key,x,y,idle,held);
            assert(held<idle-12);
        }
        // Holding one half of the rocker leaves the other alone.
        for(int half=0;half<2;++half) {
            const auto& k=half ? up : dn;
            const float x=k.x+k.w*0.5f,y=k.y+k.h*0.5f;
            drawDeviceControls(renderer,p,width,0,scale,0);
            const auto idle=readPixel(surface,int(x/u*scale),int(y/u*scale));
            drawDeviceControls(renderer,p,width,0,scale,deviceKeyBit(half ? keyIdDown : keyIdUp));
            const auto held=readPixel(surface,int(x/u*scale),int(y/u*scale));
            assert(idle.r==held.r && idle.g==held.g && idle.b==held.b);
        }
        SDL_DestroyRenderer(renderer);SDL_FreeSurface(surface);
    }

    // Silkscreen: the IIIx's 'silk' 10000, which the Vx 4.1 ROM carries too, printed with black
    // discs inside the narrow box.
    const auto& silk=deviceSilkscreen(art);
    const auto& iiix=deviceSilkscreen(DeviceArt::iiix);
    assert(silk.buttons==iiix.buttons && silk.count==iiix.count && silk.unit==2 && silk.style==SilkscreenStyle::v);
    for(float scale:{2.f,4.f}) {
        const int w=int(160*scale),h=int(60*scale);
        auto* s=SDL_CreateRGBSurfaceWithFormat(0,w,h,32,SDL_PIXELFORMAT_RGBA32);
        auto* r=SDL_CreateSoftwareRenderer(s);assert(s && r);
        auto* t=createDeviceSilkscreen(r,silk,scale);assert(t);
        SDL_RenderCopy(r,t,nullptr,nullptr);SDL_DestroyTexture(t);
        auto pt=[&](float x,float y) {return brightness(readPixel(s,int(x*scale/2),int(y*scale/2)));};
        const int panel=pt(120,60);
        assert(panel>400);
        for(size_t i=0;i<4;++i) {
            const auto& sb=silk.buttons[i].bounds;
            const float cx=sb.x+sb.w*0.5f,cy=sb.y+sb.h*0.5f,R=std::min(sb.w,sb.h)*0.5f-6;
            assert(pt(cx,cy-R+2.5f)<panel-200 && pt(cx-R+2.5f,cy)<panel-200);
        }
        assert(pt(160,3.5f)<panel-200 && pt(160,116.5f)<panel-200 && pt(61.5f,60)<panel-200 && pt(258.5f,60)<panel-200);
        assert(std::abs(pt(52,60)-panel)<40 && std::abs(pt(268,60)-panel)<40);
        SDL_DestroyRenderer(r);SDL_FreeSurface(s);
    }
}

// Palm IIIc: four dark oval keys in matte collars in a straight row, two small separate oval
// scroll keys between them and the teal power key, under a dark silkscreen.
static void iiicArt() {
    const auto& p=deviceControls(DeviceArt::iiic);
    const int width=160,height=220,u=2;
    assert(p.width==320 && p.height==88 && p.unit==u && p.count==7 && p.style==DeviceControlStyle::iiic && p.navigator.w==0);
    const KeyId keys[]={keyIdHard1,keyIdHard2,keyIdHard3,keyIdHard4,keyIdUp,keyIdDown,keyIdPower};
    for(size_t i=0;i<p.count;++i)assert(p.buttons[i].key==keys[i]);
    auto at=[&](float x,float y) {
        return deviceControlAt(p,width,height,int(std::floor(x/u)),height+int(std::floor(y/u)));
    };
    const auto* b=p.buttons;
    for(size_t i=0;i<p.count;++i) {
        const auto& k=b[i].bounds;
        const auto r=deviceButtonRect(p,b[i],width,height);
        assert(r.x>=0 && r.x+r.w<=width && r.y>=height && r.y+r.h<=height+deviceControlsHeight(p));
        assert(at(k.x+k.w*0.5f,k.y+k.h*0.5f)==b[i].key);
        assert(at(k.x+2,k.y+k.h*0.5f)==b[i].key && at(k.x+k.w-3,k.y+k.h*0.5f)==b[i].key);
        if(b[i].key!=keyIdPower)assert(at(k.x+1,k.y+1)==keyInvalid && at(k.x+k.w-2,k.y+k.h-2)==keyInvalid);
        assert(at(k.x+k.w*0.5f,k.y-2)==keyInvalid && at(k.x+k.w*0.5f,k.y+k.h+1)==keyInvalid);
    }
    // A straight row with gaps, the scroll keys apart from each other and the keys either side.
    for(int k=1;k<4;++k)assert(b[k].bounds.x>b[k-1].bounds.x+b[k-1].bounds.w && b[k].bounds.y==b[0].bounds.y);
    const auto& up=b[4].bounds;const auto& dn=b[5].bounds;
    assert(up.x==dn.x && up.y+up.h<dn.y && b[1].bounds.x+b[1].bounds.w<up.x && up.x+up.w<b[2].bounds.x);
    assert(at(160,(up.y+up.h+dn.y)*0.5f)==keyInvalid && b[6].bounds.x+b[6].bounds.w<b[0].bounds.x);
    // The scroll keys are flat ovals well under half an app key's height.
    assert(up.w>up.h && dn.w>dn.h && up.h*2<b[0].bounds.h*0.8f && dn.h==up.h);
    for(float scale:{2.f,4.f}) {
        auto* surface=SDL_CreateRGBSurfaceWithFormat(0,int(width*scale),int(44*scale),32,SDL_PIXELFORMAT_RGBA32);
        auto* renderer=SDL_CreateSoftwareRenderer(surface);assert(surface && renderer);
        auto sum=[&](float x,float y) {return brightness(readPixel(surface,int(x/u*scale),int(y/u*scale)));};
        for(size_t i=0;i<p.count;++i) {
            const auto& k=b[i].bounds;
            const float x=k.x+k.w*0.5f,y=k.y+k.h*(i<4 ? 0.78f : i==6 ? 0.8f : 0.5f);
            drawDeviceControls(renderer,p,width,0,scale,0);
            const int idle=sum(x,y);
            drawDeviceControls(renderer,p,width,0,scale,deviceKeyBit(b[i].key));
            const int held=sum(x,y);
            if(held>=idle-12)std::fprintf(stderr,"IIIc key %d at %g,%g: idle %d held %d\n",b[i].key,x,y,idle,held);
            assert(held<idle-12);
        }
        SDL_DestroyRenderer(renderer);SDL_FreeSurface(surface);
    }
    // Silkscreen: the IIIx's table, the same in the IIIc ROM, light discs and box on a dark panel.
    const auto& silk=deviceSilkscreen(DeviceArt::iiic);
    assert(silk.buttons==deviceSilkscreen(DeviceArt::iiix).buttons && silk.style==SilkscreenStyle::iiic && silk.unit==2);
    for(float scale:{2.f,4.f}) {
        auto* s=SDL_CreateRGBSurfaceWithFormat(0,int(160*scale),int(60*scale),32,SDL_PIXELFORMAT_RGBA32);
        auto* r=SDL_CreateSoftwareRenderer(s);assert(s && r);
        auto* t=createDeviceSilkscreen(r,silk,scale);assert(t);
        SDL_RenderCopy(r,t,nullptr,nullptr);SDL_DestroyTexture(t);
        auto pt=[&](float x,float y) {return brightness(readPixel(s,int(x*scale/2),int(y*scale/2)));};
        const int panel=pt(120,60);
        assert(panel<260);
        for(size_t i=0;i<4;++i) {
            const auto& sb=silk.buttons[i].bounds;
            const float cx=sb.x+sb.w*0.5f,cy=sb.y+sb.h*0.5f,R=std::min(sb.w,sb.h)*0.5f-12;
            // Smaller discs than the IIIx's: the panel shows where the IIIx's would be.
            assert(std::abs(pt(cx,cy-R-3.5f)-panel)<40);
            assert(pt(cx,cy-R+2.5f)>panel+200 && pt(cx-R+2.5f,cy)>panel+200);
        }
        assert(pt(160,3.5f)>panel+200 && pt(61.5f,60)>panel+200 && pt(258.5f,60)>panel+200);
        SDL_DestroyRenderer(r);SDL_FreeSurface(s);
    }
}

// Devices that share a bar share its keys and silkscreen, each in its own body colour.
static void sharedArt() {
    const std::pair<const char*,DeviceArt> names[]={
        {"palm-iiie",DeviceArt::iiie},{"palm-iiixe",DeviceArt::iiixe},{"palm-v",DeviceArt::v},{"palm-vx",DeviceArt::vx},
        {"palm-m100",DeviceArt::m100},{"palm-m105",DeviceArt::m105},{"palm-m125",DeviceArt::m125},
        {"palm-m500",DeviceArt::m500},{"ibm-workpad-c500",DeviceArt::c500},{"palm-iiic",DeviceArt::iiic},
        {"palm-m505",DeviceArt::m505},{"palm-m130",DeviceArt::m130},{"palm-m520",DeviceArt::m520}};
    for(auto [name,art]:names)assert(deviceArt(name)==art);
    const DeviceArt groups[][5]={
        {DeviceArt::iiix,DeviceArt::iiie,DeviceArt::iiixe,DeviceArt::iiixe,DeviceArt::iiixe},
        {DeviceArt::v,DeviceArt::vx,DeviceArt::vx,DeviceArt::vx,DeviceArt::vx},
        {DeviceArt::m125,DeviceArt::m100,DeviceArt::m105,DeviceArt::m130,DeviceArt::m130},
        {DeviceArt::m515,DeviceArt::m500,DeviceArt::c500,DeviceArt::m505,DeviceArt::m520}};
    for(const auto& g:groups) {
        const auto& a=deviceControls(g[0]);
        for(int i=1;i<5;++i) {
            const auto& b=deviceControls(g[i]);
            assert(a.buttons==b.buttons && a.count==b.count && a.width==b.width && a.height==b.height && a.unit==b.unit);
        }
    }
    assert(&deviceSilkscreen(DeviceArt::iiie)==&deviceSilkscreen(DeviceArt::iiix) && &deviceSilkscreen(DeviceArt::iiixe)==&deviceSilkscreen(DeviceArt::iiix));
    // The Palm III shares the IIIx's keys and silkscreen rectangles and prints its own silkscreen.
    assert(deviceControls(DeviceArt::iii).buttons==deviceControls(DeviceArt::iiix).buttons);
    assert(deviceSilkscreen(DeviceArt::iii).buttons==deviceSilkscreen(DeviceArt::iiix).buttons);
    assert(&deviceSilkscreen(DeviceArt::iii)!=&deviceSilkscreen(DeviceArt::iiix));
    assert(&deviceSilkscreen(DeviceArt::vx)==&deviceSilkscreen(DeviceArt::v));
    assert(&deviceSilkscreen(DeviceArt::m100)==&deviceSilkscreen(DeviceArt::m125) && &deviceSilkscreen(DeviceArt::m105)==&deviceSilkscreen(DeviceArt::m125));
    assert(&deviceSilkscreen(DeviceArt::c500)==&deviceSilkscreen(DeviceArt::m500));
    assert(&deviceSilkscreen(DeviceArt::m130)==&deviceSilkscreen(DeviceArt::m125) && &deviceSilkscreen(DeviceArt::m520)==&deviceSilkscreen(DeviceArt::m505));
    assert(deviceSilkscreen(DeviceArt::m505).buttons==deviceSilkscreen(DeviceArt::m125).buttons);
    // The IIIc has its own bar.
    assert(deviceControls(DeviceArt::iiic).buttons!=deviceControls(DeviceArt::iiix).buttons);
    // Body colour low in the strip between the keys, away from every key.
    auto body=[](DeviceArt art) {
        const auto& p=deviceControls(art);
        auto* s=SDL_CreateRGBSurfaceWithFormat(0,320,p.height,32,SDL_PIXELFORMAT_RGBA32);
        auto* r=SDL_CreateSoftwareRenderer(s);assert(s && r);
        drawDeviceControls(r,p,160,0,2,0);
        const auto& k0=p.buttons[0].bounds;const auto& k1=p.buttons[1].bounds;
        const auto c=readPixel(s,(k0.x+k0.w+k1.x)/2,p.height-8);
        SDL_DestroyRenderer(r);SDL_FreeSurface(s);
        return c;
    };
    auto differ=[&](DeviceArt a,DeviceArt b) {
        const auto x=body(a),y=body(b);
        return std::abs(int(x.r)-y.r)+std::abs(int(x.g)-y.g)+std::abs(int(x.b)-y.b)>=6;
    };
    assert(differ(DeviceArt::iiix,DeviceArt::iiie) && differ(DeviceArt::iiix,DeviceArt::iiixe) && differ(DeviceArt::iiie,DeviceArt::iiixe));
    // The Palm III's grey is clearly lighter than the IIIx family's.
    for(auto art:{DeviceArt::iiix,DeviceArt::iiie,DeviceArt::iiixe})
        assert(brightness(body(DeviceArt::iii))>brightness(body(art))+60);
    assert(differ(DeviceArt::v,DeviceArt::vx) && differ(DeviceArt::m100,DeviceArt::m105) && differ(DeviceArt::m100,DeviceArt::m125));
    assert(differ(DeviceArt::m125,DeviceArt::m130) && differ(DeviceArt::m100,DeviceArt::m130));
    const DeviceArt m515s[]={DeviceArt::m515,DeviceArt::m500,DeviceArt::c500,DeviceArt::m505,DeviceArt::m520};
    for(size_t i=0;i<5;++i)for(size_t j=i+1;j<5;++j)assert(differ(m515s[i],m515s[j]));
    // The c500 is black.
    const auto c=body(DeviceArt::c500);
    assert(c.r<80 && c.g<80 && c.b<80);
}

static void tg50Art() {
    const auto& p=deviceControls(DeviceArt::tg50);
    const int width=320,height=320;
    const DeviceControlView all{},noKeyboard{false,true},noTab{true,false},neither{false,false};
    assert(p.width==320 && p.height==224 && p.unit==1 && p.style==DeviceControlStyle::tg50 && p.navigator.w==0);
    assert(p.count==8+42+4 && p.keyboardHeight==176 && p.sideTabWidth==38);
    assert(deviceSilkscreen(DeviceArt::tg50).count==0);
    // The strip shrinks without the keyboard; with the side tab it scales up to the full body width.
    assert(deviceControlsHeight(p)==251 && deviceControlsHeight(p,noTab)==224);
    assert(deviceControlsHeight(p,noKeyboard)==54 && deviceControlsHeight(p,neither)==48);
    assert(deviceControlsWidth(p,width)==358 && deviceControlsWidth(p,width,noKeyboard)==358);
    assert(deviceControlsWidth(p,width,noTab)==320 && deviceControlsWidth(p,width,neither)==320);
    // Every key once: the app row, all 42 keyboard keys and the tab's four; none of the Zodiac's keys.
    std::vector<int> seen(keyIdCount,0);
    for(size_t i=0;i<p.count;++i)++seen[p.buttons[i].key];
    for(int k=keyIdHard1;k<keyIdCount;++k)assert(seen[k]==(k==keyIdLeft || k==keyIdRight || k==keyIdSelect || k==keyIdPower || k==keyIdVoice || k==keyIdHold || k==keyIdHotSync || k>=keyIdFunction ? 0 : 1));
    // Strip units to window pixels: the side tab stays 1:1, the rest scales with the window width.
    auto at=[&](float x,float y,const DeviceControlView& view) {
        const DeviceControlTransform t(p,width,view);
        if(x<0)return deviceControlAt(p,width,height,int(std::floor(t.sidebarLeft+x)),height+int(std::floor(y)),view);
        const float c=std::floor(x)+0.5f,r=std::floor(y)+0.5f;
        return deviceControlAt(p,width,height,int(std::floor(t.left+c*t.scale)),height+int(std::floor(r*t.scale)),view);
    };
    for(size_t i=0;i<p.count;++i) {
        const auto& b=p.buttons[i];const auto& k=b.bounds;
        const bool keyboard=b.key>=keyIdKeyboard,tab=b.key>=keyIdJogUp && b.key<=keyIdBack;
        assert(b.section==(keyboard ? DeviceControlSection::keyboard : tab ? DeviceControlSection::sideTab : DeviceControlSection::main));
        // Inside the strip and clear of its edges; the tab's keys inside its panel, right of the screen.
        assert(tab || (k.y>=4 && k.y+k.h<=(keyboard ? p.height-8 : 48-4)));
        if(tab) {
            const auto& t=p.sideTab;
            assert(k.x>t.x && k.x+k.w<t.x+t.w && k.y>t.y && k.y+k.h<t.y+t.h && t.x+t.w==0);
            assert(t.w==38 && k.w==30 && k.x-t.x==4 && t.x+t.w-k.x-k.w==4);
        } else assert(k.x>=4 && k.x+k.w<=width-4);
        if(keyboard)assert(k.y>=48);
        const float cx=k.x+k.w*0.5f,cy=k.y+k.h*0.5f;
        const bool rocker=b.key==keyIdUp || b.key==keyIdDown;
        assert(at(cx,cy,all)==b.key);
        if(!rocker)assert(at(k.x,cy,all)==b.key && at(k.x+k.w-1,cy,all)==b.key);
        // Rounded corners miss; half a unit past each side hits nothing, but for the rocker's split.
        // The rocker's halves meet across the split; the pill check below covers them.
        if(!rocker)assert(at(k.x,k.y,all)==keyInvalid && at(k.x+k.w-1,k.y+k.h-1,all)==keyInvalid);
        assert(at(k.x-1,cy,all)==keyInvalid && at(k.x+k.w,cy,all)==keyInvalid);
        if(b.key!=keyIdDown)assert(at(cx,k.y-1,all)==keyInvalid);
        if(b.key!=keyIdUp)assert(at(cx,k.y+k.h,all)==keyInvalid);
        // Hiding a part takes its keys' hit areas with it and leaves the rest.
        assert(at(cx,cy,noKeyboard)==(keyboard ? keyInvalid : b.key));
        assert(at(cx,cy,noTab)==(tab ? keyInvalid : b.key));
        assert(at(cx,cy,neither)==(keyboard || tab ? keyInvalid : b.key));
    }
    // Keyboard rows: 27x24 keys, gaps of 4 across and 10 down, the rows below set in.
    for(size_t i=1;i<p.count;++i) {
        const auto& a=p.buttons[i-1].bounds;const auto& b=p.buttons[i].bounds;
        if(p.buttons[i-1].key>=keyIdKeyboard && p.buttons[i].key>=keyIdKeyboard && a.y==b.y) {
            assert(b.x-(a.x+a.w)==4);
            assert(at(a.x+a.w+2,a.y+a.h*0.5f,all)==keyInvalid);
        }
    }
    // Keyboard ids follow the ROM's matrix: drive 2-7, column 0-6 of its code table.
    auto button=[&](KeyId id) -> const DeviceButton& {
        for(size_t j=0;j<p.count;++j)if(p.buttons[j].key==id)return p.buttons[j];
        abort();
    };
    auto key=[&](int drive,int column) -> const SDL_Rect& {return button(tg50Key(drive,column)).bounds;};
    assert(tg50Key(2,0)==keyIdKeyboard && tg50Key(7,6)==keyIdVoice-1);
    const std::pair<std::pair<int,int>,const char*> named[]={
        {{2,1},"Q"},{{3,5},"P"},{{2,6},"H"},{{5,6},"L"},{{3,0},"Tab"},{{6,1},"N"},{{6,3},"Comma"},
        {{6,4},"Full stop"},{{6,5},"Up"},{{6,6},"Down"},{{7,1},"Space"},{{7,2},"Minus"},{{7,3},"Left"},
        {{7,4},"Right"},{{7,5},"Enter"},{{7,6},"Backspace"},
        {{2,0},"Caps lock"},{{4,0},"Shift"},{{5,0},"Ctrl"},{{6,0},"Blue shift"},{{7,0},"Red shift"}};
    for(auto [dc,label]:named)assert(std::strcmp(button(tg50Key(dc.first,dc.second)).label,label)==0);
    assert(key(2,1).x==7 && key(3,5).x+key(3,5).w==313 && key(4,1).x==23 && key(5,1).x==key(4,2).x);
    // Rows start Q, A, Tab, Ctrl and Shift; the modifier column runs Caps, Tab, Shift, Ctrl,
    // Blue, Red down drives 2-7.
    const std::pair<int,int> first[]={{2,1},{4,1},{3,0},{5,0},{4,0}};
    for(int row=1;row<5;++row) {
        const auto& r=key(first[row].first,first[row].second);
        assert(r.y-key(first[row-1].first,first[row-1].second).y==34);
        assert(at(r.x+10,r.y-5,all)==keyInvalid);
    }
    // App row: Up over Down with no gap, gaps to the slim keys either side and round keys at the ends.
    const DeviceButton* b=p.buttons;
    assert(b[0].key==keyIdHome && b[7].key==keyIdGraffiti && b[3].key==keyIdUp && b[4].key==keyIdDown);
    const auto& up=b[3].bounds;const auto& dn=b[4].bounds;
    assert(up.x==dn.x && up.y+up.h==dn.y && at(160,dn.y-1,all)==keyIdUp && at(160,dn.y,all)==keyIdDown);
    // The halves hit the drawn pill split at its middle: every pixel centre round it hits
    // exactly where the pill is, so the curved ends miss just outside the outline. Checked
    // without the side tab, where the strip is drawn 1:1.
    const SDL_Rect pill{up.x,up.y,up.w,dn.y+dn.h-up.y};
    assert(b[3].shape.w==pill.w && b[3].shape.h==pill.h && b[4].shape.y==pill.y && b[3].corner==pill.h*0.5f);
    for(int y=pill.y-3;y<pill.y+pill.h+3;++y)for(int x=pill.x-3;x<pill.x+pill.w+3;++x) {
        const float d=deviceRoundedDistance(pill,pill.h*0.5f,x+0.5f,y+0.5f);
        assert(at(x,y,noTab)==(d<=0 ? (y<dn.y ? keyIdUp : keyIdDown) : keyInvalid));
    }
    assert(at(pill.x+1,pill.y+1,noTab)==keyInvalid && at(pill.x+1,pill.y+pill.h-2,noTab)==keyInvalid);
    assert(at(pill.x+pill.w-2,pill.y+1,noTab)==keyInvalid && at(pill.x+pill.w-2,pill.y+pill.h-2,noTab)==keyInvalid);
    for(int i:{0,1,2,4,5,6}) {
        const auto& l=b[i].bounds;const auto& r=b[i==2 ? 3 : i+1].bounds;
        assert(r.x-(l.x+l.w)>=4 && at((l.x+l.w+r.x)*0.5f,30,all)==keyInvalid);
    }
    // Side tab: jog up, press, jog down, then Back, with gaps between, level with the app row.
    const auto& t=p.buttons+50;
    assert(t[0].key==keyIdJogUp && t[1].key==keyIdJogPress && t[2].key==keyIdJogDown && t[3].key==keyIdBack);
    assert(t[0].bounds.y+height>=80 && t[3].bounds.y+height<height);
    for(int i=1;i<4;++i) {
        const auto& a=t[i-1].bounds;const auto& c=t[i].bounds;
        assert(c.y>a.y+a.h && at(a.x+a.w*0.5f,a.y+a.h,all)==keyInvalid);
    }
    assert(at(-38,-180,all)==keyInvalid && at(-1,-180,all)==keyInvalid);

    // Keys past bit 31 and on the side tab go through the event handler's pointer path:
    // pressed, shown in PressedButtons, released on leaving the key, on button up and on focus loss.
    {
        Guest guest;guest.setDisplay({320,320,0,160});DisplayConfiguration display=guest.display();
        TouchInput input(&guest,p,1,display,Rotation::portrait_0);
        auto centre=[&](KeyId id) {
            for(size_t i=0;i<p.count;++i)if(p.buttons[i].key==id) {
                const auto k=deviceButtonRect(p,p.buttons[i],width,height,all);return std::pair<int,int>{k.x+k.w/2,k.y+k.h/2};
            }
            abort();
        };
        const KeyId z=tg50Key(5,1),bs=tg50Key(7,6);
        assert(z>31 && bs==keyIdVoice-1);
        auto [zx,zy]=centre(z);
        mouse(SDL_MOUSEBUTTONDOWN,zx,zy);input.HandleEvents();guest.expect({{z,true}});
        assert(input.PressedButtons()==deviceKeyBit(z) && (input.PressedButtons()>>32)!=0);
        mouse(SDL_MOUSEMOTION,zx,zy-14);input.HandleEvents();guest.expect({{z,false}});assert(!input.PressedButtons());
        mouse(SDL_MOUSEBUTTONUP,zx,zy-14);input.HandleEvents();guest.expect({});
        auto [bx,by]=centre(bs);
        mouse(SDL_MOUSEBUTTONDOWN,bx,by);input.HandleEvents();guest.expect({{bs,true}});
        assert(input.PressedButtons()==deviceKeyBit(bs));
        window(SDL_WINDOWEVENT_FOCUS_LOST);input.HandleEvents();guest.expect({{bs,false}});assert(!input.PressedButtons());
        mouse(SDL_MOUSEBUTTONUP,bx,by);input.HandleEvents();guest.expect({});
        for(KeyId id:{keyIdBack,keyIdJogPress,keyIdHome}) {
            auto [x,y]=centre(id);
            mouse(SDL_MOUSEBUTTONDOWN,x,y);input.HandleEvents();guest.expect({{id,true}});
            assert(input.PressedButtons()==deviceKeyBit(id));
            mouse(SDL_MOUSEBUTTONUP,x,y);input.HandleEvents();guest.expect({{id,false}});assert(!input.PressedButtons());
        }
        SDL_Event home{};
        home.type = SDL_KEYDOWN; home.key.keysym.sym = SDLK_F6;
        input.HandleEvent(home); guest.expect({{keyIdHome,true}});
        home.key.repeat = 1; input.HandleEvent(home); guest.expect({});
        window(SDL_WINDOWEVENT_FOCUS_LOST); input.HandleEvents();
        guest.expect({{keyIdHome,false}});
        home.type = SDL_KEYUP; home.key.repeat = 0; input.HandleEvent(home);
        guest.expect({});
        guest.noPen();
    }

    // Pressed states, and the hidden parts drawn or left out.
    for(float scale:{1.f,2.f}) {
        const int sw=int(358*scale),sh=int((320+deviceControlsHeight(p))*scale);
        auto* surface=SDL_CreateRGBSurfaceWithFormat(0,sw,sh,32,SDL_PIXELFORMAT_RGBA32);
        auto* renderer=SDL_CreateSoftwareRenderer(surface);assert(surface && renderer);
        // Strip units to surface pixels: the side tab is drawn 1:1, the rest scaled to the full width.
        const DeviceControlTransform t(p,width,all);
        auto px=[&](float x,float y) {
            return x<0 ? std::pair<int,int>{int((t.sidebarLeft+x)*scale),int((y+320)*scale)}
                       : std::pair<int,int>{int((t.left+x*t.scale)*scale),int((320+y*t.scale)*scale)};
        };
        auto sum=[&](float x,float y) {auto [sx,sy]=px(x,y);return brightness(readPixel(surface,sx,sy));};
        for(size_t i=0;i<p.count;++i) {
            const auto& k=p.buttons[i].bounds;const KeyId id=p.buttons[i].key;
            // A spot clear of legends, icons and the light line: low on most keys, beside the
            // dimple or the jog press's dot, near the ends of the rocker's halves.
            float x=k.x+k.w*0.5f,y=k.y+k.h*0.85f;
            if(id==keyIdHome || id==keyIdGraffiti)y=k.y+k.h-4.5f;
            if(id==keyIdUp || id==keyIdDown)x=k.x+10,y=k.y+k.h*0.5f;
            if(id==keyIdJogPress)x=k.x+k.w*0.5f+6,y=k.y+k.h*0.5f;
            if(id==keyIdJogUp || id==keyIdJogDown)x=k.x+4,y=k.y+k.h*0.5f;
            if(id>=keyIdKeyboard)x=k.x+5;
            drawDeviceSidebar(renderer,p,width,height,scale,0);
            drawDeviceControls(renderer,p,width,height,scale,0);
            const int idle=sum(x,y);
            drawDeviceSidebar(renderer,p,width,height,scale,deviceKeyBit(id));
            drawDeviceControls(renderer,p,width,height,scale,deviceKeyBit(id));
            const int held=sum(x,y);
            if(held>=idle-12)std::fprintf(stderr,"TG50 key %d at %g,%g scale %g: idle %d held %d\n",id,x,y,scale,idle,held);
            assert(held<idle-12);
        }
        // Holding one half of the rocker leaves the other alone.
        for(int half=0;half<2;++half) {
            const float x=up.x+10,y=half ? up.y+3 : dn.y+dn.h-3;
            drawDeviceSidebar(renderer,p,width,height,scale,0);
            drawDeviceControls(renderer,p,width,height,scale,0);
            const auto [sx,sy]=px(x,y);
            const auto idle=readPixel(surface,sx,sy);
            drawDeviceControls(renderer,p,width,height,scale,deviceKeyBit(half ? keyIdDown : keyIdUp));
            const auto held=readPixel(surface,sx,sy);
            assert(idle.r==held.r && idle.g==held.g && idle.b==held.b);
        }
        // Hiding the keyboard leaves only the app row, hiding the sidebar restores LCD x0.
        const auto mark=[&] {SDL_SetRenderDrawColor(renderer,255,0,255,255);SDL_RenderClear(renderer);};
        auto magenta=[&](int x,int y) {const auto c=readPixel(surface,int(x*scale),int(y*scale));return c.r==255 && c.g==0 && c.b==255;};
        mark();drawDeviceControls(renderer,p,width,height,scale,0,noKeyboard);
        assert(!magenta(200,340) && magenta(200,400));
        mark();drawDeviceControls(renderer,p,width,height,scale,0,neither);
        assert(magenta(337,340) && magenta(160,400) && !magenta(38,330));
        mark();drawDeviceControls(renderer,p,width,height,scale,0,noTab);
        assert(magenta(337,340) && !magenta(5,520));
        mark();drawDeviceSidebar(renderer,p,width,height,scale,0);
        drawDeviceControls(renderer,p,width,height,scale,0,all);
        assert(!magenta(353,543) && !magenta(0,0) && !magenta(0,543));
        // The two margin pixels carry the sidebar material down to the keyboard's top edge at 320,
        // which runs the full width.
        for(int y=310;y<320;++y) {
            const auto c=readPixel(surface,0,int(y*scale));
            assert(c.r>90 && c.r<220 && c.g>90 && c.g<220);
        }
        SDL_DestroyRenderer(renderer);SDL_FreeSurface(surface);
    }
}

static void t415BesideButtons();
// Sony CLIE T415: the VZ board, staged, with its silkscreen and bar sizes in the profile. Four oval keys on a tray round an hourglass rocker under the
// 320x320 LCD and its silkscreen, and the TG50's Jog Dial and Back on a side tab left of the LCD.
static void t415Art() {
    const auto& p=deviceControls(DeviceArt::t415);
    const int width=320,height=448;
    const auto* profile=deviceProfileNamed5("sony-clie-t415");
    assert(profile && profile->support==DeviceSupport5::experimentalDesktop && profile->board==DeviceBoard5::vz328);
    assert(profile->frontend.silkscreenHeight==deviceSilkscreen(DeviceArt::t415).height &&
           profile->frontend.stripHeight==p.height && profile->frontend.sideTabWidth==p.sideTabWidth);
    assert(profile->art==DeviceArt::t415 && profile->defaultDisplay==DisplayMode::mode_320x320);
    assert(deviceArt("sony-clie-t415")==DeviceArt::t415);
    assert(p.width==320 && p.height==104 && p.unit==1 && p.style==DeviceControlStyle::t415 && p.navigator.w==0);
    assert(p.count==10 && p.keyboardHeight==0 && p.sideTabWidth==38);
    const DeviceControlView all{},noTab{true,false};
    // The tab widens the window; there is no keyboard, so the keyboard placement puts the tab
    // beside the silkscreen and buttons (checked at the end).
    assert(deviceControlsHeight(p)==104 && deviceControlsHeight(p,noTab)==104);
    assert(deviceControlsWidth(p,width)==358 && deviceControlsWidth(p,width,noTab)==320);
    assert(!deviceSideTabBelowScreen(p,deviceControlView(true,JogPlacement::keyboard)));
    assert(deviceScreenLeft(p,deviceControlView(true,JogPlacement::keyboard))==0);
    assert(deviceScreenLeft(p,deviceControlView(true,JogPlacement::screen))==38);
    assert(deviceScreenLeft(p,deviceControlView(true,JogPlacement::hidden))==0);
    const KeyId keys[]={keyIdHard1,keyIdHard2,keyIdHard3,keyIdHard4,keyIdUp,keyIdDown,
                        keyIdJogUp,keyIdJogPress,keyIdJogDown,keyIdBack};
    for(size_t i=0;i<p.count;++i)assert(p.buttons[i].key==keys[i]);
    // Strip units to window pixels: x 0 is the LCD's left edge, the tab's keys are to its left.
    auto at=[&](float x,float y,const DeviceControlView& view) {
        return deviceControlAt(p,width,height,int(std::floor(x))+deviceScreenLeft(p,view),height+int(std::floor(y)),view);
    };
    for(size_t i=0;i<p.count;++i) {
        const auto& b=p.buttons[i];const auto& k=b.bounds;
        const bool tab=i>=6,rocker=b.key==keyIdUp || b.key==keyIdDown;
        assert(b.section==(tab ? DeviceControlSection::sideTab : DeviceControlSection::main));
        if(tab) {
            // Inside the tab, 4 units from its sides, beside the top half of the LCD.
            const auto& t=p.sideTab;
            assert(k.x-t.x==4 && t.x+t.w-k.x-k.w==4 && t.x+t.w==0 && k.y>t.y && k.y+k.h<t.y+t.h);
            assert(k.y>=-height && k.y+k.h<=-height+320/2+50);
        } else assert(k.x>=4 && k.x+k.w<=width-4 && k.y>=4 && k.y+k.h<=p.height-4);
        const auto r=deviceButtonRect(p,b,width,height,all);
        assert(deviceControlAt(p,width,height,r.x+r.w/2,r.y+r.h/2,all)==b.key);
        const float cx=k.x+k.w*0.5f,cy=k.y+k.h*0.5f;
        assert(at(cx,cy,all)==b.key);
        assert(at(cx,cy,noTab)==(tab ? keyInvalid : b.key));
        // Rounded corners miss; one unit past each side hits nothing, but across the rocker's split.
        if(!rocker)assert(at(k.x,k.y,all)==keyInvalid && at(k.x+k.w-1,k.y+k.h-1,all)==keyInvalid);
        assert(at(k.x+2,cy,all)==b.key && at(k.x+k.w-3,cy,all)==b.key);
        assert(at(k.x-1,cy,all)==keyInvalid && at(k.x+k.w,cy,all)==keyInvalid);
        if(b.key!=keyIdDown)assert(at(cx,k.y-1,all)==keyInvalid);
        if(b.key!=keyIdUp)assert(at(cx,k.y+k.h,all)==keyInvalid);
    }
    const auto* b=p.buttons;
    // Four wide slats left to right in one level row, the narrow rocker between the pairs.
    for(int k=1;k<4;++k)assert(b[k].bounds.x>b[k-1].bounds.x+b[k-1].bounds.w && b[k].bounds.y==b[0].bounds.y);
    for(int k=0;k<4;++k)assert(b[k].bounds.w>b[k].bounds.h*1.5f);
    assert(b[4].shape.w<b[0].bounds.w/2+4 && b[4].shape.y==b[0].bounds.y && b[4].shape.h==b[0].bounds.h);
    const auto& up=b[4].bounds;const auto& dn=b[5].bounds;
    assert(up.x==dn.x && up.y+up.h==dn.y && b[1].bounds.x+b[1].bounds.w<up.x && up.x+up.w<b[2].bounds.x);
    assert(up.x+up.w/2==160);
    assert(at(160,up.y+3,all)==keyIdUp && at(160,dn.y+dn.h-4,all)==keyIdDown);
    assert(at(160,dn.y-1,all)==keyIdUp && at(160,dn.y,all)==keyIdDown);
    for(int k=0;k<3;++k) {
        const auto& l=b[k==2 ? 4 : k].bounds;const auto& r=b[k==0 ? 1 : k==1 ? 4 : 2].bounds;
        assert(at((l.x+l.w+r.x)*0.5f,56,all)==keyInvalid);
    }
    assert(at((b[2].bounds.x+b[2].bounds.w+b[3].bounds.x)*0.5f,56,all)==keyInvalid);
    // The jog parts stack with gaps: up, the wheel, down, then Back.
    for(int k=7;k<10;++k)assert(b[k].bounds.y>b[k-1].bounds.y+b[k-1].bounds.h);

    // Every key has a visible pressed state at 1x and 2x, and holding one half of the rocker
    // leaves the other alone.
    for(float scale:{1.f,2.f}) {
        const int sw=int(358*scale),sh=int((height+104)*scale);
        auto* surface=SDL_CreateRGBSurfaceWithFormat(0,sw,sh,32,SDL_PIXELFORMAT_RGBA32);
        auto* renderer=SDL_CreateSoftwareRenderer(surface);assert(surface && renderer);
        auto sum=[&](float x,float y) {return brightness(readPixel(surface,int((x+38)*scale),int((y+height)*scale)));};
        auto draw=[&](DeviceKeyMask held) {
            drawDeviceSidebar(renderer,p,width,height,scale,held);
            drawDeviceControls(renderer,p,width,height,scale,held);
        };
        for(size_t i=0;i<p.count;++i) {
            const auto& k=b[i].bounds;const KeyId id=b[i].key;
            // A spot clear of icons and chevrons.
            float x=k.x+k.w*0.5f,y=k.y+k.h*0.85f;
            if(id==keyIdUp || id==keyIdDown)x=k.x+k.w*0.5f+12,y=id==keyIdUp ? k.y+7 : k.y+k.h-7;
            if(id==keyIdJogPress)x=k.x+k.w*0.5f+6,y=k.y+k.h*0.5f;
            if(id==keyIdJogUp || id==keyIdJogDown)x=k.x+4,y=k.y+k.h*0.5f;
            draw(0);
            const int idle=sum(x,y);
            draw(deviceKeyBit(id));
            const int held=sum(x,y);
            if(held>=idle-12)std::fprintf(stderr,"T415 key %d at %g,%g scale %g: idle %d held %d\n",id,x,y,scale,idle,held);
            assert(held<idle-12);
        }
        for(int half=0;half<2;++half) {
            const float x=up.x+up.w*0.5f+12,y=half ? up.y+7 : dn.y+dn.h-7;
            draw(0);
            const auto idle=readPixel(surface,int((x+38)*scale),int((y+height)*scale));
            draw(deviceKeyBit(half ? keyIdDown : keyIdUp));
            const auto held=readPixel(surface,int((x+38)*scale),int((y+height)*scale));
            assert(idle.r==held.r && idle.g==held.g && idle.b==held.b);
        }
        // The tab and the strip's bottom corners are body metal, not the clear colour; the strip
        // and the ledge under the slats are the black surround.
        SDL_SetRenderDrawColor(renderer,255,0,255,255);SDL_RenderClear(renderer);
        draw(0);
        for(auto [x,y]:std::initializer_list<std::pair<int,int>>{{2,2},{2,height-2},{2,height+8},{2,height+95},{356,height+98}}) {
            const auto c=readPixel(surface,int(x*scale),int(y*scale));
            assert(!(c.r==255 && c.g==0 && c.b==255) && c.r>90 && c.r<240);
        }
        for(auto [x,y]:std::initializer_list<std::pair<int,int>>{{38+1,height+20},{38+318,height+20},{38+100,height+88}}) {
            const auto c=readPixel(surface,int(x*scale),int(y*scale));
            assert(c.r<40 && c.g<40 && c.b<40);
        }
        SDL_DestroyRenderer(renderer);SDL_FreeSurface(surface);
    }

    // Silkscreen: the ROM's SilkScreenVenice 'silk' 10000, doubled from row 160 and kept to the panel.
    const auto& silk=deviceSilkscreen(DeviceArt::t415);
    assert(silk.count==7 && silk.width==320 && silk.height==128 && silk.unit==1 && silk.style==SilkscreenStyle::t415);
    const std::pair<SilkscreenIcon,SDL_Rect> rom[]={
        {SilkscreenIcon::home,{0,168,17,20}},{SilkscreenIcon::menu,{0,193,17,19}},
        {SilkscreenIcon::calc,{143,168,20,20}},{SilkscreenIcon::find,{143,196,20,20}},
        {SilkscreenIcon::letters,{27,213,11,9}},{SilkscreenIcon::numbers,{126,214,11,9}},
        {SilkscreenIcon::contrast,{0,215,2,8}}};
    for(auto [icon,r]:rom) {
        size_t found=0;
        for(size_t i=0;i<silk.count;++i)if(silk.buttons[i].icon==icon) {
            const auto& sb=silk.buttons[i].bounds;++found;
            const int x0=std::max(0,r.x*2),x1=std::min(320,(r.x+r.w)*2);
            assert(sb.x==x0 && sb.w==x1-x0 && sb.y==(r.y-160)*2 && sb.h==r.h*2 && sb.y+sb.h<=silk.height);
        }
        assert(found==1);
    }
    auto same=[](SDL_Rect a,SDL_Rect c) {return a.x==c.x && a.y==c.y && a.w==c.w && a.h==c.h;};
    assert(same(silk.letters,{52,16,122,106}) && same(silk.numbers,{174,16,94,108}));
    for(float scale:{1.f,2.f}) {
        const int w=int(320*scale),h=int(128*scale);
        auto* s=SDL_CreateRGBSurfaceWithFormat(0,w,h,32,SDL_PIXELFORMAT_RGBA32);
        auto* r=SDL_CreateSoftwareRenderer(s);assert(s && r);
        auto* t=createDeviceSilkscreen(r,silk,scale);assert(t);
        int tw,th;SDL_QueryTexture(t,nullptr,nullptr,&tw,&th);assert(tw==w && th==h);
        SDL_RenderCopy(r,t,nullptr,nullptr);SDL_DestroyTexture(t);
        auto pt=[&](float x,float y) {return brightness(readPixel(s,int(x*scale),int(y*scale)));};
        // Black panel; pale tiles with dark glyphs inside the four button areas; the box's light
        // sides and split marks.
        const int panel=pt(110,60);
        assert(panel<90);
        for(size_t i=0;i<4;++i) {
            const auto& sb=silk.buttons[i].bounds;
            const float R=std::min(sb.w,sb.h)*0.5f-1.5f,cx=sb.x+sb.w*0.5f,cy=sb.y+sb.h*0.5f;
            assert(cx-R>=0 && cx+R<=320 && cy-R>=0 && cy+R<=128);
            const int tile=pt(cx-R+2,cy-R+2);
            assert(tile>panel+300 && std::abs(pt(cx-R-1,cy)-panel)<40);
            int darkest=1000;
            for(float y=cy-R+3;y<cy+R-3;y+=0.5f)for(float x=cx-R+3;x<cx+R-3;x+=0.5f)darkest=std::min(darkest,pt(x,y));
            assert(darkest<tile-150);
        }
        assert(pt(52.25f,60)>panel+150 && pt(267.75f,60)>panel+150 && pt(174,15)>panel+150 && pt(174,123)>panel+150);
        assert(std::abs(pt(174,60)-panel)<30 && std::abs(pt(48,60)-panel)<30);
        SDL_DestroyRenderer(r);SDL_FreeSurface(s);
    }

    t415BesideButtons();
}

// T415 jog controls beside the buttons: the LCD spans the window and the tab sits left of the
// silkscreen and strip, both drawn at (320-38)/320 from x 38, the strip's top 15 rows higher.
static void t415BesideButtons() {
    const auto& p=deviceControls(DeviceArt::t415);
    const auto& silk=deviceSilkscreen(DeviceArt::t415);
    const int width=320,height=448;
    const auto beside=deviceControlView(true,JogPlacement::keyboard),screen=deviceControlView(true,JogPlacement::screen);
    const auto hidden=deviceControlView(true,JogPlacement::hidden);
    auto same=[](SDL_Rect a,SDL_Rect c) {return a.x==c.x && a.y==c.y && a.w==c.w && a.h==c.h;};
    assert(p.silkscreenHeight==silk.height && deviceSideTabBesideButtons(p,beside));
    assert(!deviceSideTabBesideButtons(p,screen) && !deviceSideTabBesideButtons(p,hidden) && !deviceSideTabBelowScreen(p,beside));
    // The TG50 has a keyboard, so its keyboard placement is unchanged, keyboard shown or not.
    const auto& tg50=deviceControls(DeviceArt::tg50);
    assert(tg50.silkscreenHeight==0 && !deviceSideTabBesideButtons(tg50,beside) &&
           !deviceSideTabBesideButtons(tg50,deviceControlView(false,JogPlacement::keyboard)));
    // Full-width LCD; the silkscreen narrows with the strip and the window gets shorter.
    const DeviceControlTransform transform(p,width,beside);
    assert(deviceScreenLeft(p,beside)==0 && deviceControlsWidth(p,width,beside)==width);
    assert(transform.left==38 && std::fabs(transform.scale-282.f/320)<1e-6f && transform.top==113-128);
    const int bottom=height+deviceControlsHeight(p,width,beside);
    assert(bottom==320+113+92);
    const SDL_Rect sr=deviceSilkscreenRect(p,silk,width,height,beside);
    assert(same(sr,{38,320,282,113}));
    assert(same(deviceSilkscreenRect(p,silk,width,height,screen),{38,320,320,128}));
    assert(same(deviceSilkscreenRect(p,silk,width,height,hidden),{0,320,320,128}));
    // Each key's window rectangle: jog keys in the tab beside the silkscreen and strip, the rest
    // right of the tab below the silkscreen. Centres hit their key, two pixels out does not.
    int tabTop=bottom,tabBottom=0;
    for(size_t i=0;i<p.count;++i) {
        const auto& b=p.buttons[i];
        const auto r=deviceButtonRect(p,b,width,height,beside);
        if(b.section==DeviceControlSection::sideTab) {
            assert(r.x>=0 && r.x+r.w<=38 && r.y>=320 && r.y+r.h<=bottom);
            tabTop=std::min(tabTop,r.y);tabBottom=std::max(tabBottom,r.y+r.h);
        } else assert(r.x>=38 && r.x+r.w<=width && r.y>=sr.y+sr.h && r.y+r.h<=bottom);
        const int cx=r.x+r.w/2,cy=r.y+r.h/2;
        assert(deviceControlAt(p,width,height,cx,cy,beside)==b.key);
        assert(deviceControlAt(p,width,height,r.x-2,cy,beside)!=b.key);
        assert(deviceControlAt(p,width,height,r.x+r.w+1,cy,beside)!=b.key);
        if(b.key!=keyIdDown)assert(deviceControlAt(p,width,height,cx,r.y-2,beside)!=b.key);
        if(b.key!=keyIdUp)assert(deviceControlAt(p,width,height,cx,r.y+r.h+1,beside)!=b.key);
        // Nothing hits on the LCD or the silkscreen.
        assert(deviceControlAt(p,width,height,cx,319,beside)==keyInvalid);
    }
    for(int y=sr.y;y<sr.y+sr.h;y+=4)for(int x=sr.x;x<sr.x+sr.w;x+=4)
        assert(deviceControlAt(p,width,height,x,y,beside)==keyInvalid);
    // The tab's keys are centred on the silkscreen and strip together.
    assert(std::abs((tabTop-320)-(bottom-tabBottom))<=1);

    // Silkscreen taps map back to the ROM's rectangles: each button's drawn rectangle, a pixel in
    // from its edges, reads inside it; the panel's corners read 0,0 and 319,127.
    auto point=[&](int x,int y) {return deviceSilkscreenPoint(sr,silk,x,y);};
    assert(point(sr.x,sr.y).x==0 && point(sr.x,sr.y).y==0);
    assert(point(sr.x+sr.w-1,sr.y+sr.h-1).x==319 && point(sr.x+sr.w-1,sr.y+sr.h-1).y==127);
    auto inside=[](SDL_Point q,const SDL_Rect& b) {return q.x>=b.x && q.x<b.x+b.w && q.y>=b.y && q.y<b.y+b.h;};
    for(size_t i=0;i<silk.count;++i) {
        const auto& b=silk.buttons[i].bounds;
        const float kx=float(sr.w)/320,ky=float(sr.h)/128;
        const int x0=int(std::ceil(sr.x+b.x*kx)),x1=int(std::floor(sr.x+(b.x+b.w)*kx))-1;
        const int y0=int(std::ceil(sr.y+b.y*ky)),y1=int(std::floor(sr.y+(b.y+b.h)*ky))-1;
        assert(x1>x0 && y1>y0);
        for(int x:{x0,(x0+x1)/2,x1})for(int y:{y0,(y0+y1)/2,y1})assert(inside(point(x,y),b));
        assert(!inside(point(x0-2,(y0+y1)/2),b) || b.x==0);
        assert(!inside(point(x1+2,(y0+y1)/2),b) || b.x+b.w>=320);
        assert(!inside(point((x0+x1)/2,y0-2),b) && !inside(point((x0+x1)/2,y1+2),b));
    }
    // The same mapping on the full-size silkscreen is one to one.
    const SDL_Rect full=deviceSilkscreenRect(p,silk,width,height,hidden);
    for(int y=full.y;y<full.y+full.h;y+=7)for(int x=0;x<width;x+=7) {
        const auto q=deviceSilkscreenPoint(full,silk,x,y);
        assert(q.x==x && q.y==y-full.y);
    }

    // Drawn at 1x and 2x: the silkscreen, tab and strip cover everything below the LCD, the four
    // silkscreen tiles sit where their taps read, and every key darkens where it hits when held.
    for(float scale:{1.f,2.f}) {
        const int sw=int(width*scale),sh=int(bottom*scale);
        auto* surface=SDL_CreateRGBSurfaceWithFormat(0,sw,sh,32,SDL_PIXELFORMAT_RGBA32);
        auto* renderer=SDL_CreateSoftwareRenderer(surface);assert(surface && renderer);
        auto draw=[&](DeviceKeyMask held) {
            SDL_SetRenderDrawColor(renderer,255,0,255,255);SDL_RenderClear(renderer);
            auto* t=createDeviceSilkscreen(renderer,silk,scale*transform.scale);assert(t);
            const SDL_Rect d{int(sr.x*scale),int(sr.y*scale),int(sr.w*scale),int(sr.h*scale)};
            SDL_RenderCopy(renderer,t,nullptr,&d);SDL_DestroyTexture(t);
            drawDeviceSidebar(renderer,p,width,height,scale,held,beside);
            drawDeviceControls(renderer,p,width,height,scale,held,beside);
        };
        auto sum=[&](float x,float y) {return brightness(readPixel(surface,int(x*scale),int(y*scale)));};
        draw(0);
        for(int y=int(320*scale);y<sh;++y)for(int x=0;x<sw;++x) {
            const auto c=readPixel(surface,x,y);
            assert(!(c.r==255 && c.g==0 && c.b==255));
        }
        // One black body: the tab is dark like the silkscreen and surround, with no divider at the
        // tab's edge, and metal only below the body's bottom edge, the bottom left corner included.
        assert(tabTop>326);
        for(int x:{1,2,37,38,39,40})for(int y:{326,330,380,sr.y+sr.h+20})
            if(x>=37 || y<tabTop)assert(sum(float(x),float(y))<120);
        for(auto [x,y]:std::initializer_list<std::pair<int,int>>{{1,bottom-2},{36,bottom-2},{width-2,bottom-2}}) {
            const auto c=readPixel(surface,int(x*scale),int(y*scale));
            assert(c.r>90 && c.r<240);
        }
        assert(sum(39,sr.y+sr.h+20)<120 && sum(width-2,sr.y+sr.h+20)<120);
        for(size_t i=0;i<4;++i) {
            const auto& b=silk.buttons[i].bounds;
            const float x=sr.x+(b.x+b.w*0.5f)*sr.w/320.f,y=sr.y+(b.y+b.h*0.5f)*sr.h/128.f;
            assert(inside(point(int(x),int(y)),b));
            // Pale tile corner, inside the icon's margin.
            const float tx=sr.x+(b.x+b.w*0.5f-std::min(b.w,b.h)*0.5f+4)*sr.w/320.f;
            const float ty=sr.y+(b.y+b.h*0.5f-std::min(b.w,b.h)*0.5f+4)*sr.h/128.f;
            assert(sum(tx,ty)>sum(110*sr.w/320.f+sr.x,sr.y+60*sr.h/128.f)+300);
        }
        for(size_t i=0;i<p.count;++i) {
            const auto& b=p.buttons[i];const auto& k=b.bounds;const KeyId id=b.key;
            // A spot clear of icons and chevrons, as above, in strip or tab units.
            float x=k.x+k.w*0.5f,y=k.y+k.h*0.85f;
            if(id==keyIdUp || id==keyIdDown)x=k.x+k.w*0.5f+12,y=id==keyIdUp ? k.y+7 : k.y+k.h-7;
            if(id==keyIdJogPress)x=k.x+k.w*0.5f+6,y=k.y+k.h*0.5f;
            if(id==keyIdJogUp || id==keyIdJogDown)x=k.x+4,y=k.y+k.h*0.5f;
            const bool tab=b.section==DeviceControlSection::sideTab;
            const float wx=tab ? transform.sidebarLeft+x : transform.left+x*transform.scale;
            const float wy=tab ? height+transform.sidebarTop+y : height+transform.top+y*transform.scale;
            assert(deviceControlAt(p,width,height,int(wx),int(wy),beside)==id);
            draw(0);
            const int idle=sum(wx,wy);
            draw(deviceKeyBit(id));
            const int held=sum(wx,wy);
            if(held>=idle-12)std::fprintf(stderr,"T415 beside key %d at %g,%g scale %g: idle %d held %d\n",id,wx,wy,scale,idle,held);
            assert(held<idle-12);
        }
        SDL_DestroyRenderer(renderer);SDL_FreeSurface(surface);
    }
}

// Devices without a keyboard or side tab draw and hit the same whatever the view, and keys
// past bit 31 leave their art alone.
static void viewsLeaveOlderDevices() {
    const DeviceControlView views[]={{false,true},{true,false},{false,false}};
    for(auto art:{DeviceArt::tx,DeviceArt::e2,DeviceArt::zire72,DeviceArt::m515,DeviceArt::iiix}) {
        const auto& p=deviceControls(art);
        const int width=320/p.unit,height=200,sh=deviceControlsHeight(p);
        assert(p.keyboardHeight==0 && p.sideTabWidth==0);
        for(const auto& view:views) {
            assert(deviceControlsHeight(p,view)==sh && deviceControlsWidth(p,width,view)==width);
            for(int y=height;y<height+sh;++y)for(int x=0;x<width;++x)
                assert(deviceControlAt(p,width,height,x,y,view)==deviceControlAt(p,width,height,x,y));
        }
        for(float scale:{1.f,2.f}) {
            const int w=int(width*scale),h=int(sh*scale);
            auto* a=SDL_CreateRGBSurfaceWithFormat(0,w,h,32,SDL_PIXELFORMAT_RGBA32);
            auto* b=SDL_CreateRGBSurfaceWithFormat(0,w,h,32,SDL_PIXELFORMAT_RGBA32);
            auto* ra=SDL_CreateSoftwareRenderer(a);auto* rb=SDL_CreateSoftwareRenderer(b);
            const DeviceKeyMask held=deviceKeyBit(keyIdHard2)|deviceKeyBit(keyIdDown);
            drawDeviceControls(ra,p,width,0,scale,held);
            drawDeviceControls(rb,p,width,0,scale,held|deviceKeyBit(KeyId(keyIdKeyboard+20))|deviceKeyBit(KeyId(keyIdVoice-1)),
                               views[2]);
            for(int y=0;y<h;++y)assert(std::memcmp(static_cast<Uint8*>(a->pixels)+y*a->pitch,
                                                   static_cast<Uint8*>(b->pixels)+y*b->pitch,size_t(w)*4)==0);
            SDL_DestroyRenderer(ra);SDL_DestroyRenderer(rb);SDL_FreeSurface(a);SDL_FreeSurface(b);
        }
    }
}

// Jog controls left of the keyboard: the LCD takes the full width, the strip narrows to fit
// beside the tab and keeps its proportions; without the keyboard the tab goes back beside the LCD.
static void tg50JogBesideKeyboard() {
    const auto& p=deviceControls(DeviceArt::tg50);
    const int width=320,height=320;
    const auto beside=deviceControlView(true,JogPlacement::keyboard),screen=deviceControlView(true,JogPlacement::screen);
    const auto hidden=deviceControlView(true,JogPlacement::hidden),fallback=deviceControlView(false,JogPlacement::keyboard);
    assert(beside.keyboard && beside.sideTab && beside.sideTabBesideKeyboard && deviceSideTabBelowScreen(p,beside));
    assert(screen.sideTab && !screen.sideTabBesideKeyboard && !hidden.sideTab && !deviceSideTabBelowScreen(p,fallback));
    JogPlacement parsed;
    assert(parseJogPlacement("hidden",parsed) && parsed==JogPlacement::hidden);
    assert(parseJogPlacement("screen",parsed) && parsed==JogPlacement::screen);
    assert(parseJogPlacement("keyboard",parsed) && parsed==JogPlacement::keyboard && !parseJogPlacement("left",parsed));
    // Older devices ignore the placement.
    assert(!deviceSideTabBelowScreen(deviceControls(DeviceArt::tx),beside) && deviceScreenLeft(deviceControls(DeviceArt::tx),beside)==0);
    assert(deviceScreenLeft(p,beside)==0 && deviceControlsWidth(p,width,beside)==320 && deviceControlsHeight(p,beside)==198);
    assert(deviceScreenLeft(p,fallback)==38 && deviceControlsWidth(p,width,fallback)==358 && deviceControlsHeight(p,fallback)==54);
    assert(deviceControlsWidth(p,width,hidden)==320 && deviceControlsHeight(p,hidden)==224);
    const DeviceControlTransform t(p,width,beside);
    assert(t.left==38 && t.sidebarLeft==38 && std::fabs(t.scale-282.f/320)<1e-6f && t.sidebarTop==244);
    const DeviceControlTransform ts(p,width,fallback);
    assert(ts.sidebarTop==0 && ts.sidebarLeft==38);
    const int strip=deviceControlsHeight(p,beside);
    for(size_t i=0;i<p.count;++i) {
        const auto& b=p.buttons[i];
        const auto r=deviceButtonRect(p,b,width,height,beside);
        if(b.section==DeviceControlSection::sideTab) {
            // The tab keys stay 30 pixels wide with 4 pixel margins, inside the strip's height.
            assert(r.x==4 && r.w==30 && r.h==b.bounds.h);
            assert(r.y>height && r.y+r.h<height+strip);
        } else {
            // Everything else right of the tab, scaled the same both ways.
            assert(r.x>=38 && r.x+r.w<=width && r.y>=height && r.y+r.h<=height+strip);
            assert(std::abs(r.w-b.bounds.w*t.scale)<=1 && std::abs(r.h-b.bounds.h*t.scale)<=1);
        }
        // Hit areas line up with the drawn rectangles in every placement.
        for(const auto& view : {beside,screen,fallback}) {
            const auto k=deviceButtonRect(p,b,width,height,view);
            if(!deviceControlShown(b,view))continue;
            assert(deviceControlAt(p,width,height,k.x+k.w/2,k.y+k.h/2,view)==b.key);
        }
    }
    // Every pixel that hits a key is inside that key's drawn rectangle.
    for(const auto& view : {beside,screen,fallback,hidden}) {
        const int w=deviceControlsWidth(p,width,view),top=deviceScreenLeft(p,view) ? 0 : height;
        for(int y=top;y<height+deviceControlsHeight(p,view);++y)for(int x=0;x<w;++x) {
            const KeyId key=deviceControlAt(p,width,height,x,y,view);
            if(key==keyInvalid)continue;
            bool inside=false;
            for(size_t i=0;i<p.count;++i) {
                if(p.buttons[i].key!=key)continue;
                const auto k=deviceButtonRect(p,p.buttons[i],width,height,view);
                inside=deviceControlShown(p.buttons[i],view) && x>=k.x-1 && x<=k.x+k.w && y>=k.y-1 && y<=k.y+k.h;
            }
            assert(inside);
        }
    }
    // Drawn: no tab beside the LCD, held keys darken where they hit, the body runs the full width.
    for(float scale:{1.f,1.25f,2.f}) {
        const int sw=int(width*scale),sh=int((height+strip)*scale);
        auto* surface=SDL_CreateRGBSurfaceWithFormat(0,sw,sh,32,SDL_PIXELFORMAT_RGBA32);
        auto* renderer=SDL_CreateSoftwareRenderer(surface);assert(surface && renderer);
        SDL_SetRenderDrawColor(renderer,255,0,255,255);SDL_RenderClear(renderer);
        drawDeviceSidebar(renderer,p,width,height,scale,0,beside);
        auto c=readPixel(surface,int(17*scale),int(154*scale));assert(c.r==255 && c.g==0 && c.b==255);
        for(size_t i=0;i<p.count;++i) {
            const auto& b=p.buttons[i];
            if(b.section==DeviceControlSection::keyboard && b.key%5)continue;
            const auto r=deviceButtonRect(p,b,width,height,beside);
            // A spot clear of legends and icons, as in tg50Art.
            float x=r.x+r.w*0.5f,y=r.y+r.h*0.85f;
            if(b.key==keyIdHome || b.key==keyIdGraffiti)y=r.y+r.h-4.5f*t.scale;
            if(b.key==keyIdUp || b.key==keyIdDown)x=r.x+10*t.scale,y=r.y+r.h*0.5f;
            if(b.key==keyIdJogPress)x=r.x+r.w*0.5f+6,y=r.y+r.h*0.5f;
            if(b.key==keyIdJogUp || b.key==keyIdJogDown)x=r.x+4,y=r.y+r.h*0.5f;
            if(b.key>=keyIdKeyboard)x=r.x+5*t.scale;
            const int px=int(x*scale),py=int(y*scale);
            drawDeviceControls(renderer,p,width,height,scale,0,beside);
            const int idle=brightness(readPixel(surface,px,py));
            drawDeviceControls(renderer,p,width,height,scale,deviceKeyBit(b.key),beside);
            const int held=brightness(readPixel(surface,px,py));
            if(held>=idle-12)std::fprintf(stderr,"TG50 beside keyboard key %d at %d,%d scale %g: idle %d held %d\n",b.key,px,py,scale,idle,held);
            assert(held<idle-12);
        }
        for(int x : {0,37,38,319}) {
            const auto d=readPixel(surface,int(x*scale),int((height+strip-2)*scale));
            assert(!(d.r==255 && d.g==0 && d.b==255));
        }
        // The bezel's dark lower edge runs across the tab too.
        assert(brightness(readPixel(surface,int(10*scale),int((height+0.5f)*scale)))<
               brightness(readPixel(surface,int(10*scale),int((height+6)*scale))));
        SDL_DestroyRenderer(renderer);SDL_FreeSurface(surface);
    }
}

static void tg50HostKeyboard();
static void tg50PadAttachWhileHeld();
// Windows Mobile iPAQs: no board yet. Strips 480 units wide under 480- and 240-wide screens:
// four app keys either side of a five-way, and the h4350's thumb keyboard, which hides.
static void ipaqArt() {
    struct Case { const char* name; DeviceArt art; int width, height, unit, units; DeviceControlStyle style; };
    const Case cases[]={{"hp-ipaq-210",DeviceArt::hpIpaq210,480,640,1,150,DeviceControlStyle::ipaq210},
                        {"hp-ipaq-rx1950",DeviceArt::hpIpaqRx1950,240,320,2,178,DeviceControlStyle::rx1950},
                        {"hp-ipaq-h4350",DeviceArt::hpIpaqH4350,240,320,2,324,DeviceControlStyle::h4350}};
    for(const auto& c:cases) {
        assert(deviceArt(c.name)==c.art && !deviceSilkscreen(c.art).count);
        const auto& p=deviceControls(c.art);
        const int width=c.width,height=c.height,u=c.unit;
        assert(p.width==480 && p.height==c.units && p.unit==u && p.style==c.style && p.width==width*u);
        const bool keyboard=c.art==DeviceArt::hpIpaqH4350;
        assert(p.count==(keyboard ? 48u : 9u) && p.keyboardHeight==(keyboard ? 208 : 0));
        const KeyId keys[]={keyIdHard1,keyIdHard2,keyIdHard3,keyIdHard4,keyIdUp,keyIdDown,keyIdLeft,keyIdRight,keyIdSelect};
        for(size_t i=0;i<9;++i)assert(p.buttons[i].key==keys[i] && p.buttons[i].section==DeviceControlSection::main);
        auto at=[&](float x,float y,const DeviceControlView& view={}) {
            return deviceControlAt(p,width,height,int(std::floor(x/u)),height+int(std::floor(y/u)),view);
        };
        const auto* b=p.buttons;const auto& n=p.navigator;const auto& sel=p.select;
        // App keys: their middles and the middles of their sides hit; corners of the round ones miss.
        for(int k=0;k<4;++k) {
            const auto& r=b[k].bounds;
            assert(r.x>=0 && r.x+r.w<=p.width && r.y>=0 && r.y+r.h<=p.height-p.keyboardHeight);
            assert(at(r.x+r.w*0.5f,r.y+r.h*0.5f)==b[k].key);
            assert(at(r.x+3,r.y+r.h*0.5f)==b[k].key && at(r.x+r.w-4,r.y+r.h*0.5f)==b[k].key);
            assert(at(r.x+r.w*0.5f,r.y-3)==keyInvalid && at(r.x+r.w*0.5f,r.y+r.h+2)==keyInvalid);
            if(c.art!=DeviceArt::hpIpaq210)assert(at(r.x+2,r.y+2)==keyInvalid);
            // Window rectangles stay under the screen and inside its width.
            const auto rect=deviceButtonRect(p,b[k],width,height);
            assert(rect.x>=0 && rect.x+rect.w<=width && rect.y>=height);
            assert(deviceControlAt(p,width,height,rect.x+rect.w/2,rect.y+rect.h/2)==b[k].key);
            if(k)assert(r.x>b[k-1].bounds.x+b[k-1].bounds.w);
        }
        // Two keys each side of the five-way, with gaps to it and between them.
        assert(b[1].bounds.x+b[1].bounds.w<n.x && b[2].bounds.x>n.x+n.w);
        for(int k=1;k<4;++k)if(k!=2) {
            const float gap=(b[k-1].bounds.x+b[k-1].bounds.w+b[k].bounds.x)*0.5f;
            assert(at(gap,b[k].bounds.y+b[k].bounds.h*0.5f)==keyInvalid);
        }
        assert(at((b[1].bounds.x+b[1].bounds.w+n.x)*0.5f,n.y+n.h*0.5f)==keyInvalid);
        assert(at((n.x+n.w+b[2].bounds.x)*0.5f,n.y+n.h*0.5f)==keyInvalid);
        // Five-way: select in the middle, the four directions round it, nothing past its corners.
        const float ncx=n.x+n.w*0.5f,ncy=n.y+n.h*0.5f;
        assert(at(sel.x+sel.w*0.5f,sel.y+sel.h*0.5f)==keyIdSelect);
        assert(at(ncx,n.y+5)==keyIdUp && at(ncx,n.y+n.h-6)==keyIdDown);
        assert(at(n.x+5,ncy)==keyIdLeft && at(n.x+n.w-6,ncy)==keyIdRight);
        assert(at(n.x+1,n.y+1)==keyInvalid && at(n.x+n.w-2,n.y+n.h-2)==keyInvalid);
        if(c.art==DeviceArt::hpIpaq210) {
            // A shield wider than tall, its top level with the key strip's, hanging less than half
            // its height below the keys, round a small select key in its middle.
            const int strip=b[0].bounds.y,stripEnd=b[0].bounds.y+b[0].bounds.h;
            assert(n.w*10>=n.h*12 && n.w*10<=n.h*14 && std::abs(n.y-strip)<=4);
            assert(n.y+n.h>stripEnd && (n.y+n.h-stripEnd)*2<n.h && p.height-(n.y+n.h)<=20);
            assert(sel.w*2<n.w && sel.h*2<n.h && std::abs(sel.x+sel.w/2-int(ncx))<=1);
            assert(std::abs(sel.y+sel.h*0.5f-ncy)<=4);
            for(int k=0;k<4;++k)assert(b[k].bounds.y==strip && b[k].bounds.h==stripEnd-strip);
        }
        if(c.art==DeviceArt::hpIpaqRx1950) {
            // A near-square pad, the keys close together and to it, the outer ones higher.
            assert(n.w*100>=n.h*110 && n.w*100<=n.h*120);
            assert(b[1].bounds.x-(b[0].bounds.x+b[0].bounds.w)<=8 && b[3].bounds.x-(b[2].bounds.x+b[2].bounds.w)<=8);
            assert(n.x-(b[1].bounds.x+b[1].bounds.w)<=30 && b[2].bounds.x-(n.x+n.w)<=30);
            assert(b[0].bounds.y<b[1].bounds.y && b[3].bounds.y<b[2].bounds.y);
        }
        // Every key and direction has a visible pressed state at 1x, 2x and 3x.
        for(float scale:{1.f,2.f,3.f}) {
            const int ph=deviceControlsHeight(p,width);
            auto* surface=SDL_CreateRGBSurfaceWithFormat(0,int(width*scale),int(ph*scale),32,SDL_PIXELFORMAT_RGBA32);
            auto* renderer=SDL_CreateSoftwareRenderer(surface);assert(surface && renderer);
            auto sum=[&](float x,float y) {return brightness(readPixel(surface,int(x/u*scale),int(y/u*scale)));};
            auto check=[&](KeyId key,float x,float y) {
                drawDeviceControls(renderer,p,width,0,scale,0);
                const int idle=sum(x,y);
                drawDeviceControls(renderer,p,width,0,scale,deviceKeyBit(key));
                const int held=sum(x,y);
                if(held>=idle-12)std::fprintf(stderr,"%s key %d at %g,%g: idle %d held %d\n",c.name,key,x,y,idle,held);
                assert(held<idle-12);
            };
            for(size_t i=0;i<p.count;++i) {
                const auto& r=b[i].bounds;
                if(deviceNavigatorButton(p,b[i]))continue;
                // Away from the icon or legend.
                check(b[i].key,r.x+r.w*0.5f,r.y+r.h*(i<4 ? 0.74f : 0.86f));
            }
            check(keyIdSelect,sel.x+sel.w*0.5f,sel.y+sel.h*0.75f);
            check(keyIdUp,ncx-14,n.y+13);
            check(keyIdDown,ncx+14,n.y+n.h-13);
            check(keyIdLeft,n.x+13,ncy+8);
            check(keyIdRight,n.x+n.w-13,ncy-8);
            SDL_DestroyRenderer(renderer);SDL_FreeSurface(surface);
        }
        if(!keyboard)continue;

        // h4350 keyboard: 39 keys in four rows below the app row, in key id order, with gaps.
        const int row=p.height-p.keyboardHeight;
        for(size_t i=9;i<p.count;++i) {
            const auto& r=b[i].bounds;
            assert(b[i].section==DeviceControlSection::keyboard && b[i].key==h4350Key(int(i-9)));
            assert(r.y>=row && r.y+r.h<=p.height && r.x>=0 && r.x+r.w<=p.width);
            assert(at(r.x+r.w*0.5f,r.y+r.h*0.5f)==b[i].key);
            assert(at(r.x+r.w*0.5f,r.y-3)==keyInvalid && at(r.x-3,r.y+r.h*0.5f)==keyInvalid);
        }
        for(size_t i=0;i<9;++i)assert(b[i].bounds.y+b[i].bounds.h<=row);
        // Hiding the keyboard takes off exactly its rows: the window loses keyboardHeight units,
        // the row's keys hit where they did, the keyboard's don't hit at all, and the row draws the
        // same down to where its lower corners start.
        const DeviceControlView hidden{false,true,false};
        assert(deviceControlsHeight(p,width)==p.height/u && deviceControlsHeight(p,width,hidden)==row/u);
        assert(deviceControlsUnits(p,hidden)==row && deviceControlsWidth(p,width,hidden)==width);
        for(int y=0;y<row;y+=2)for(int x=0;x<p.width;x+=2)assert(at(x,y)==at(x,y,hidden));
        for(size_t i=9;i<p.count;++i) {
            const auto& r=b[i].bounds;
            for(int y=r.y;y<r.y+r.h;y+=2)for(int x=r.x;x<r.x+r.w;x+=2)assert(at(x,y,hidden)!=b[i].key);
        }
        for(float scale:{1.f,2.f}) {
            const int w=int(width*scale),hShown=int(deviceControlsHeight(p,width)*scale),hHidden=int(deviceControlsHeight(p,width,hidden)*scale);
            auto* shown=SDL_CreateRGBSurfaceWithFormat(0,w,hShown,32,SDL_PIXELFORMAT_RGBA32);
            auto* bare=SDL_CreateRGBSurfaceWithFormat(0,w,hShown,32,SDL_PIXELFORMAT_RGBA32);
            auto* r1=SDL_CreateSoftwareRenderer(shown);auto* r2=SDL_CreateSoftwareRenderer(bare);
            SDL_SetRenderDrawColor(r2,255,0,255,255);SDL_RenderClear(r2);
            drawDeviceControls(r1,p,width,0,scale,0);
            drawDeviceControls(r2,p,width,0,scale,0,hidden);
            // Nothing drawn below the row when hidden.
            for(int x=0;x<w;x+=3) {
                const auto px=readPixel(bare,x,hHidden+1);
                assert(px.r==255 && px.g==0 && px.b==255);
            }
            // Above its rounded corners the row is identical.
            const int same=int((row-32)/u*scale);
            for(int y=0;y<same;++y)for(int x=0;x<w;x+=2) {
                const auto a=readPixel(shown,x,y),d=readPixel(bare,x,y);
                assert(a.r==d.r && a.g==d.g && a.b==d.b);
            }
            SDL_DestroyRenderer(r1);SDL_DestroyRenderer(r2);SDL_FreeSurface(shown);SDL_FreeSurface(bare);
        }
    }
}

static void zireAndM515() {
    // Art comes from the device table, by internal type for built devices and by name for all.
    assert(deviceArt(deviceTypeTX)==DeviceArt::tx && deviceArt(deviceTypeE2)==DeviceArt::e2);
    assert(deviceArt(deviceTypePV)==DeviceArt::none && deviceArt(deviceTypeFrankenE2)==DeviceArt::e2);
    assert(deviceArt("palm-tx")==DeviceArt::tx && deviceArt("palm-e2")==DeviceArt::e2);
    assert(deviceArt("palm-zire-72")==DeviceArt::zire72 && deviceArt("palm-m515")==DeviceArt::m515);
    assert(deviceArt("palm-iiix")==DeviceArt::iiix && deviceArt("sony-clie-tg50")==DeviceArt::tg50);
    assert(deviceArt("tungsten-e2")==DeviceArt::none && deviceArt("")==DeviceArt::none && deviceArt(nullptr)==DeviceArt::none);
    assert(&deviceControls(deviceTypeTX)==&deviceControls(DeviceArt::tx) && &deviceSilkscreen(deviceTypeE2)==&deviceSilkscreen(DeviceArt::e2));
    assert(deviceControls(deviceTypeTX).unit==1 && deviceControls(deviceTypeE2).unit==1 && deviceSilkscreen(deviceTypeE2).unit==1);
    for(auto art:{DeviceArt::zire72,DeviceArt::m515,DeviceArt::m500,DeviceArt::c500,DeviceArt::m505,DeviceArt::m520}) {
        artDevice(art);
        artSilkscreen(art);
    }
    for(auto art:{DeviceArt::iiix,DeviceArt::iiie,DeviceArt::iiixe,DeviceArt::iii})iiixArt(art);
    for(auto art:{DeviceArt::m125,DeviceArt::m100,DeviceArt::m105,DeviceArt::m130})m125Art(art);
    iiicArt();
    for(auto art:{DeviceArt::v,DeviceArt::vx})vArt(art);
    sharedArt();
    tg50Art();
    t415Art();
    tg50JogBesideKeyboard();
    tg50HostKeyboard();
    tg50PadAttachWhileHeld();
    viewsLeaveOlderDevices();
    ipaqArt();
}

static void tg50ScreenBounds() {
    for(float scale : {1.f,1.25f,1.75f,2.f}) {
        for(auto rotation : {Rotation::portrait_0,Rotation::landscape_90,Rotation::portrait_180,Rotation::landscape_270}) {
            Guest guest(deviceTypeTG50);guest.setDisplay({320,320,0,224});auto display=guest.display();
            TouchInput input(&guest,scale,display,rotation);
            const int left=int(38*scale),extent=int(320*scale);
            auto pointer=[&](Uint32 type,int x,int y) {
                SDL_Event e{};e.type=type;e.button.button=SDL_BUTTON_LEFT;e.button.x=x;e.button.y=y;
                input.HandleEvent(e);
            };
            for(int corner : {0,1}) {
                const int p=corner ? extent-1 : 0,g=corner ? 319 : 0,opposite=319-g;
                int gx=g,gy=g;
                if(rotation==Rotation::landscape_90)gx=opposite;
                if(rotation==Rotation::portrait_180)gx=gy=opposite;
                if(rotation==Rotation::landscape_270)gy=opposite;
                pointer(SDL_MOUSEBUTTONDOWN,left+p,p);guest.pen(true,gx,gy);
                pointer(SDL_MOUSEBUTTONUP,left+p,p);guest.pen(false);
            }
            for(auto [x,y] : {std::pair<int,int>{left-1,0},{left+extent,0},{left,-1},{left,extent}}) {
                pointer(SDL_MOUSEBUTTONDOWN,x,y);guest.noPen();guest.expect({});
                pointer(SDL_MOUSEBUTTONUP,x,y);guest.noPen();guest.expect({});
            }
        }
    }
}

static void tg50Visibility() {
    const auto& controls=deviceControls(deviceTypeTG50);
    for(bool keyboard : {false,true}) for(auto jog : {JogPlacement::hidden,JogPlacement::screen,JogPlacement::keyboard})
    for(auto rotation : {Rotation::portrait_0,Rotation::landscape_90,Rotation::portrait_180,Rotation::landscape_270})
    for(auto fit : {WindowFit::none,WindowFit::fit,WindowFit::whole,WindowFit::fill})
    for(float scale : {1.f,1.25f,1.75f,2.f}) {
        if(fit!=WindowFit::none && scale!=1)continue;
        const DeviceControlView view=deviceControlView(keyboard,jog);
        const bool beside=keyboard && jog==JogPlacement::keyboard;
        const int deviceWidth=jog==JogPlacement::hidden || beside ? 320 : 358;
        const int deviceHeight=keyboard ? (beside ? 518 : jog==JogPlacement::hidden ? 544 : 571)
                                        : (jog==JogPlacement::hidden ? 368 : 374);
        assert(deviceWidth==deviceControlsWidth(controls,320,view) && deviceHeight==320+deviceControlsHeight(controls,view));
        const int ww=fit==WindowFit::none ? int(deviceWidth*scale) : 521;
        const int wh=fit==WindowFit::none ? int(deviceHeight*scale) : 761;
        Guest guest(deviceTypeTG50);guest.setDisplay({320,320,0,224});auto display=guest.display();
        guest.frame.assign(320*320,0xffffffff);
        auto* win=SDL_CreateWindow("TG50 visibility",0,0,ww,wh,0);assert(win);
        {
            SdlRenderer renderer(win,&guest,scale,display,rotation,false,fit,0x1a1a1c,view);
            assert(renderer.Valid());renderer.Draw(true);
            const auto layout=renderer.Layout();
            if(fit!=WindowFit::none) {
                const auto expected=fitWindowLayout(fit,deviceWidth,deviceHeight,ww,wh);
                assert(layout.width==expected.width && layout.height==expected.height);
                assert(layout.x==expected.x && layout.y==expected.y);
                assert(layout.scaleX==expected.scaleX && layout.scaleY==expected.scaleY);
            }
            TouchInput input(&guest,scale,display,rotation,view);
            input.SetDirectCapture(false);input.SetLayout(layout,fit!=WindowFit::none);
            auto pixel=[&](float x,float y) {
                return std::pair<int,int>{int(std::floor(layout.x+(x+0.5f)*layout.scaleX)),int(std::floor(layout.y+(y+0.5f)*layout.scaleY))};
            };
            auto pointer=[&](Uint32 type,int x,int y) {
                SDL_Event e{};e.type=type;e.button.button=SDL_BUTTON_LEFT;e.button.x=x;e.button.y=y;
                input.HandleEvent(e);
            };
            // All shown controls, including the app row, keep press/release and layout-release behaviour.
            for(size_t i=0;i<controls.count;++i) {
                const auto& b=controls.buttons[i];const auto r=deviceButtonRect(controls,b,320,320,view);
                const auto [x,y]=pixel(r.x+r.w/2,r.y+r.h/2);
                pointer(SDL_MOUSEBUTTONDOWN,x,y);
                const bool shown=deviceControlShown(b,view);
                if(shown) {
                    guest.expect({{b.key,true}});assert(input.PressedButtons()==deviceKeyBit(b.key));
                    input.SetLayout(layout,fit!=WindowFit::none);guest.expect({{b.key,false}});
                } else guest.expect({});
                pointer(SDL_MOUSEBUTTONUP,x,y);guest.expect({});guest.noPen();
                assert(!input.PressedButtons() && !input.WantsCapture());
            }
            // The first and last LCD columns stay pen input after moving the sidebar out.
            for(int gx : {0,319}) {
                auto [x,y]=windowPoint(rotation,1,320,320,gx,160);
                auto at=pixel(x+deviceScreenLeft(controls,view),y);
                if(fit==WindowFit::none) {
                    at=windowPoint(rotation,scale,320,320,gx,160);
                    at.first+=int(deviceScreenLeft(controls,view)*scale);
                }
                pointer(SDL_MOUSEBUTTONDOWN,at.first,at.second);guest.pen(true,gx,160);
                input.SetRotation(rotation);guest.pen(false);
            }
            for(auto [x,y] : {std::pair<int,int>{deviceScreenLeft(controls,view)-1,0},
                             {deviceScreenLeft(controls,view)+320,0},
                             {deviceScreenLeft(controls,view),-1},{deviceScreenLeft(controls,view),320}}) {
                const auto at=pixel(x,y);
                pointer(SDL_MOUSEBUTTONDOWN,at.first,at.second);guest.noPen();guest.expect({});
                pointer(SDL_MOUSEBUTTONUP,at.first,at.second);guest.noPen();guest.expect({});
            }
            // Touches use the selected device extent and release on focus loss.
            for(size_t i=0;i<controls.count;++i) {
                const auto& b=controls.buttons[i];if(!deviceControlShown(b,view))continue;
                const auto r=deviceButtonRect(controls,b,320,320,view);
                const auto [x,y]=pixel(r.x+r.w/2,r.y+r.h/2);
                SDL_Event e{};e.type=SDL_FINGERDOWN;e.tfinger.type=e.type;e.tfinger.windowID=SDL_GetWindowID(win);
                e.tfinger.touchId=1;e.tfinger.fingerId=1;e.tfinger.x=(x+0.5f)/ww;e.tfinger.y=(y+0.5f)/wh;
                input.HandleEvent(e);guest.expect({{b.key,true}});
                SDL_Event focus{};focus.type=SDL_WINDOWEVENT;focus.window.event=SDL_WINDOWEVENT_FOCUS_LOST;
                input.HandleEvent(focus);guest.expect({{b.key,false}});assert(!input.PressedButtons());
            }
            auto* shot=SDL_CreateRGBSurfaceWithFormat(0,ww,wh,32,SDL_PIXELFORMAT_RGBA32);assert(shot);
            assert(SDL_RenderReadPixels(SDL_GetRenderer(win),nullptr,shot->format->format,shot->pixels,shot->pitch)==0);
            const auto [lx,ly]=pixel(deviceScreenLeft(controls,view)+4,40);
            const auto white=readPixel(shot,lx,ly);assert(white.r==255 && white.g==255 && white.b==255);
            if(scale==1 && fit==WindowFit::none && rotation==Rotation::portrait_0) {
                if(const char* directory=std::getenv("FROND_TG50_SCREENSHOT_DIR")) {
                    const char* placement=jog==JogPlacement::hidden ? "hidden" : jog==JogPlacement::screen ? "screen" : "keyboard";
                    const std::string path=std::string(directory)+"/tg50-visibility-keyboard"+(keyboard ? "1" : "0")+"-jog-"+placement+".png";
                    assert(IMG_SavePNG(shot,path.c_str())==0);
                }
            }
            SDL_FreeSurface(shot);
        }
        SDL_DestroyWindow(win);
    }
}

// The display command's argument, and a live renderer and input switching view and fit
// the way the SDL and guest threads do: held controls release and hit areas follow.
static void tg50LiveDisplay() {
    DisplayChange change;std::string error;
    assert(parseDisplayChange("fit=fill smooth=on keyboard=off jog=keyboard",true,change,error));
    assert(change.fit==WindowFit::fill && change.smooth==true && change.keyboard==false && change.jog==JogPlacement::keyboard);
    assert(parseDisplayChange("smooth=off",false,change,error) && !change.fit && change.smooth==false && !change.keyboard && !change.jog);
    assert(parseDisplayChange("fit=none",false,change,error) && change.fit==WindowFit::none);
    for(const char* bad : {"","fit=big","smooth=yes","keyboard","jog=left","size=fit","fit=fit extra"})
        assert(!parseDisplayChange(bad,true,change,error) && !error.empty());
    assert(!parseDisplayChange("keyboard=on",false,change,error) && !parseDisplayChange("jog=hidden",false,change,error));
    // buttons= works on any device and leaves the button bar art out of the layout, except the TG50's.
    assert(parseDisplayChange("buttons=off",false,change,error) && change.buttons==false);
    assert(parseDisplayChange("buttons=on fit=fit",false,change,error) && change.buttons==true);
    assert(!parseDisplayChange("buttons=maybe",false,change,error));
    {
        DisplaySettings shown;assert(shown.buttons);
        DisplayChange off;assert(parseDisplayChange("buttons=off",false,off,error));
        shown.Apply(off);assert(!shown.buttons);
        for(DeviceType5 device : {deviceTypeZodiac2,deviceTypeTX,deviceTypeTG50}) {
            DeviceControlView view;
            const bool barBefore=deviceControls(device,view).count>0;
            view.bare=true;
            const auto& after=deviceControls(device,view);
            if(device==deviceTypeTG50) assert(after.count>0);
            else assert(barBefore && after.count==0 && deviceControlsHeight(after,320,view)==0 && deviceScreenLeft(after,view)==0);
        }
        // Input keeps the device's own profile while its art is left out.
        DeviceControlView bareZodiac;bareZodiac.bare=true;
        const auto& drawn=deviceControls(deviceTypeZodiac2,bareZodiac);
        const auto& input=deviceControls(deviceArt(deviceTypeZodiac2),bareZodiac.gamepad);
        assert(drawn.count==0 && drawn.style!=DeviceControlStyle::zodiac);
        assert(input.style==DeviceControlStyle::zodiac && input.count>0);
        bool hasFunction=false,hasStick=false;
        for(size_t i=0;i<input.count;++i) {
            if(input.buttons[i].key>=keyIdFunction)hasFunction=true;
            if(input.buttons[i].icon==DeviceControlIcon::stick)hasStick=true;
        }
        assert(hasFunction && hasStick);
    }
    DisplaySettings settings{WindowFit::fit,false,true,JogPlacement::screen};
    DisplayChange first,second;
    assert(parseDisplayChange("fit=whole keyboard=off",true,first,error) && parseDisplayChange("fit=fill jog=hidden",true,second,error));
    first.Merge(second);settings.Apply(first);
    assert(settings.fit==WindowFit::fill && !settings.smooth && !settings.keyboard && settings.jog==JogPlacement::hidden);

    const auto& controls=deviceControls(deviceTypeTG50);
    Guest guest(deviceTypeTG50);guest.setDisplay({320,320,0,224});auto display=guest.display();
    guest.frame.assign(320*320,0xffffffff);
    const float scale=1.25f;
    struct Step {WindowFit fit;bool keyboard;JogPlacement jog;};
    const Step steps[]={{WindowFit::fit,true,JogPlacement::screen},{WindowFit::fill,false,JogPlacement::hidden},
                        {WindowFit::none,true,JogPlacement::keyboard},{WindowFit::whole,false,JogPlacement::screen},
                        {WindowFit::none,false,JogPlacement::hidden}};
    auto* win=SDL_CreateWindow("TG50 live display",0,0,521,761,SDL_WINDOW_RESIZABLE);assert(win);
    TouchInput input(&guest,scale,display,Rotation::portrait_0,deviceControlView(true,JogPlacement::screen));
    input.SetDirectCapture(false);
    KeyId held=keyInvalid;
    for(const auto& step : steps) {
        const DeviceControlView view=deviceControlView(step.keyboard,step.jog);
        const bool fitted=step.fit!=WindowFit::none;
        if(!fitted) SDL_SetWindowSize(win,int(scale*deviceControlsWidth(controls,320,view)),
                                      int(scale*(320+deviceControlsHeight(controls,320,view))));
        else SDL_SetWindowSize(win,521,761);
        SdlRenderer renderer(win,&guest,scale,display,Rotation::portrait_0,true,step.fit,0,view);
        assert(renderer.Valid());renderer.Draw(true);
        const auto layout=renderer.Layout();
        // The new view releases what the old one held.
        input.SetView(view,scale);
        if(held) guest.expect({{held,false}});
        guest.expect({});assert(!input.PressedButtons());
        input.SetLayout(layout,fitted);
        auto pixel=[&](float x,float y) {
            return std::pair<int,int>{int(std::floor(layout.x+(x+0.5f)*layout.scaleX)),int(std::floor(layout.y+(y+0.5f)*layout.scaleY))};
        };
        auto pointer=[&](Uint32 type,std::pair<int,int> at) {
            SDL_Event e{};e.type=type;e.button.button=SDL_BUTTON_LEFT;e.button.x=at.first;e.button.y=at.second;
            input.HandleEvent(e);
        };
        held=keyInvalid;
        for(size_t i=0;i<controls.count;++i) {
            const auto& b=controls.buttons[i];const auto r=deviceButtonRect(controls,b,320,320,view);
            const auto at=pixel(r.x+r.w/2,r.y+r.h/2);
            pointer(SDL_MOUSEBUTTONDOWN,at);
            if(deviceControlShown(b,view)) {
                guest.expect({{b.key,true}});
                if(!held) {held=b.key;break;}
                pointer(SDL_MOUSEBUTTONUP,at);guest.expect({{b.key,false}});
            } else {guest.expect({});pointer(SDL_MOUSEBUTTONUP,at);guest.expect({});}
            guest.noPen();
        }
        assert(held && input.PressedButtons()==deviceKeyBit(held));
        // Hidden controls take no presses, and the LCD edges stay pen input.
        for(size_t i=0;i<controls.count;++i) {
            const auto& b=controls.buttons[i];if(deviceControlShown(b,view))continue;
            const auto r=deviceButtonRect(controls,b,320,320,view);const auto at=pixel(r.x+r.w/2,r.y+r.h/2);
            SDL_Event e{};e.type=SDL_FINGERDOWN;e.tfinger.type=e.type;e.tfinger.windowID=SDL_GetWindowID(win);
            int ww=0,wh=0;SDL_GetWindowSize(win,&ww,&wh);
            e.tfinger.touchId=2;e.tfinger.fingerId=i;e.tfinger.x=(at.first+0.5f)/ww;e.tfinger.y=(at.second+0.5f)/wh;
            input.HandleEvent(e);guest.expect({});guest.noPen();
        }
        for(int gx : {0,319}) {
            auto at=pixel(gx+deviceScreenLeft(controls,view),160);
            if(!fitted) at={int(gx*scale+scale/2)+int(deviceScreenLeft(controls,view)*scale),int(160*scale+scale/2)};
            SDL_Event e{};e.type=SDL_FINGERDOWN;e.tfinger.type=e.type;e.tfinger.windowID=SDL_GetWindowID(win);
            int ww=0,wh=0;SDL_GetWindowSize(win,&ww,&wh);
            e.tfinger.touchId=3;e.tfinger.fingerId=gx;e.tfinger.x=(at.first+0.5f)/ww;e.tfinger.y=(at.second+0.5f)/wh;
            input.HandleEvent(e);guest.pen(true,gx,160);
            e.type=e.tfinger.type=SDL_FINGERUP;input.HandleEvent(e);guest.pen(false);
        }
    }
    input.SetView(deviceControlView(true,JogPlacement::screen),scale);guest.expect({{held,false}});
    SDL_DestroyWindow(win);
}

static void tg50RuntimeTab() {
    for (auto fit : {WindowFit::none, WindowFit::fit})
    for(float scale : {1.f,1.25f,1.75f,2.f}) {
        if(fit!=WindowFit::none && scale!=1)continue;
        Guest guest(deviceTypeTG50); guest.setDisplay({320,320,0,224});
        auto display = guest.display(); guest.frame.assign(320*320, 0xffffffff);
        const int tall=320+deviceControlsHeight(deviceControls(DeviceArt::tg50));
        auto* window = SDL_CreateWindow("TG50 tab",0,0,int(358*scale),int(tall*scale),0); assert(window);
        {
            SdlRenderer renderer(window,&guest,scale,display,Rotation::portrait_0,false,fit);
            assert(renderer.Valid()); renderer.Draw(true);
            auto* shot = SDL_CreateRGBSurfaceWithFormat(0,int(358*scale),int(tall*scale),32,SDL_PIXELFORMAT_RGBA32); assert(shot);
            assert(SDL_RenderReadPixels(SDL_GetRenderer(window),nullptr,shot->format->format,shot->pixels,shot->pitch)==0);
            const auto jog = readPixel(shot,int(17*scale),int(154*scale));
            assert(std::max({jog.r,jog.g,jog.b}) > 20 && std::max({jog.r,jog.g,jog.b}) < 250);
            if (fit != WindowFit::none) assert(renderer.Layout().width == 358);
            // The sidebar must stop before the first LCD column, including fractional scales.
            const int left=int(38*scale),row=int(50*scale);
            for(int x : {left,left+int(320*scale)-1}) {
                const auto c=readPixel(shot,x,row);assert(c.r==255 && c.g==255 && c.b==255);
            }
            assert(readPixel(shot,left-1,row).r<240);
            if(const char* directory=std::getenv("FROND_TG50_SCREENSHOT_DIR")) {
                const std::string suffix=scale==1 ? "" : "-"+std::to_string(int(scale*100));
                const std::string path=std::string(directory)+"/tg50-native-renderer-"+(fit==WindowFit::none ? "fixed" : "fit")+suffix+".png";
                assert(IMG_SavePNG(shot,path.c_str())==0);
            }
            SDL_FreeSurface(shot);
        }
        SDL_DestroyWindow(window);
    }
    tg50ScreenBounds();
}

static void lcdScaling() {
    // A high-frequency guest frame distinguishes nearest from linear filtering.
    for(auto device:{deviceTypeTX,deviceTypeE2})
    for(float scale:{1.f,1.25f,1.5f,1.75f,2.f})
    for(auto rotation:{Rotation::portrait_0,Rotation::landscape_90,Rotation::portrait_180,Rotation::landscape_270}) {
        Guest guest(device);auto display=guest.display();
        guest.frame.resize(display.width*display.height);
        for(int y=0;y<display.height;++y)for(int x=0;x<display.width;++x)
            guest.frame[y*display.width+x]=(x%2) ? 0xffffffff : 0xff000000;
        const bool landscape=rotation==Rotation::landscape_90 || rotation==Rotation::landscape_270;
        const int width=landscape?display.height+display.graffitiHeight:display.width;
        const int height=landscape?display.width:display.height+display.graffitiHeight;
        auto* win=SDL_CreateWindow("LCD scale",0,0,width*scale,(height+deviceControls(device).height)*scale,0);assert(win);
        int blended[2]{};
        for(int smooth=0;smooth<2;++smooth) {
            SdlRenderer renderer(win,&guest,scale,display,rotation,smooth);
            renderer.Draw(true);
            auto* shot=SDL_CreateRGBSurfaceWithFormat(0,width*scale,(height+deviceControls(device).height)*scale,32,SDL_PIXELFORMAT_RGBA32);assert(shot);
            assert(SDL_RenderReadPixels(SDL_GetRenderer(win),nullptr,shot->format->format,shot->pixels,shot->pitch)==0);
            // Inspect the interior LCD, away from borders and the printed panel.
            for(int y=5;y<display.height-5;++y)for(int x=5;x<display.width-5;++x) {
                auto [wx,wy]=windowPoint(rotation,scale,display.width,display.height+display.graffitiHeight,x,y);
                const auto c=readPixel(shot,wx,wy);
                blended[smooth]+=c.r>0 && c.r<255;
            }
            SDL_FreeSurface(shot);
            bool blank=true;
            const char* path="build/step7-scale-frame.png";
            assert(renderer.SaveFramebuffer(path,blank) && !blank);
            auto* frame=IMG_Load(path);assert(frame);
            assert(frame->w==display.width && frame->h==display.height);
            for(int x=0;x<display.width;++x)assert(readPixel(frame,x,4).r==(x%2?255:0));
            SDL_FreeSurface(frame);std::remove(path);
        }
        assert(blended[0]==0);
        if(scale>1)assert(blended[1]>0);
        SDL_DestroyWindow(win);
    }
    assert(fittingWindowScale(320,564,1920,1080)==1.75f);
    assert(fittingWindowScale(320,520,1920,1080)==1.75f);
    assert(fittingWindowScale(320,564,1920,1200)==2.f);
    assert(fittingWindowScale(320,564,1280,800)==1.25f);
    assert(fittingWindowScale(320,564,500,2000)==1.5f);
    assert(fittingWindowScale(320,564,300,500)==1.f);
}

// The CLIÉ game controller attached or detached while a controller button is held: the button
// moves between the pad's key and the TG50's own.
struct CliePadGuest : Guest {
    CliePadGuest() : Guest(deviceTypeTG50) {setDisplay({320,320,0,224});}
    bool padAttached=false;
    bool GamepadSupported() const override {return true;}
    bool GamepadAttached() const override {return padAttached;}
};
static void tg50PadAttachWhileHeld() {
    CliePadGuest guest;auto display=guest.display();
    TouchInput input(&guest,1,display,Rotation::portrait_0);
    SDL_Event e{};e.type=SDL_CONTROLLERBUTTONDOWN;e.cbutton.button=SDL_CONTROLLER_BUTTON_DPAD_UP;input.HandleEvent(e);
    guest.expect({{keyIdUp,true}});
    input.FollowGamepadAttach();guest.expect({});
    guest.padAttached=true;input.FollowGamepadAttach();guest.expect({{keyIdUp,false},{keyIdPadUp,true}});
    guest.padAttached=false;input.FollowGamepadAttach();guest.expect({{keyIdUp,true},{keyIdPadUp,false}});
    e.type=SDL_CONTROLLERBUTTONUP;input.HandleEvent(e);guest.expect({{keyIdUp,false}});
}

// Add beside tg50Art() in tests/device-controls.cpp, call from main.
static void tg50HostKeyboard() {
    Guest guest(deviceTypeTG50); guest.setDisplay({320,320,0,224});
    auto display = guest.display();
    TouchInput input(&guest,1,display,Rotation::portrait_0);
    auto physical = [&](SDL_Scancode scan, bool down, bool repeat=false) {
        SDL_Event e{}; e.type = down ? SDL_KEYDOWN : SDL_KEYUP;
        e.key.keysym.scancode = scan; e.key.keysym.sym = SDL_GetKeyFromScancode(scan);
        e.key.repeat = repeat; input.HandleEvent(e);
    };
    physical(SDL_SCANCODE_LSHIFT,true); guest.expect({{tg50Key(4,0),true}});
    physical(SDL_SCANCODE_RSHIFT,true); guest.expect({});
    physical(SDL_SCANCODE_Q,true); guest.expect({{tg50Key(2,1),true}});
    physical(SDL_SCANCODE_Q,true,true); guest.expect({});
    physical(SDL_SCANCODE_LSHIFT,false); guest.expect({});
    physical(SDL_SCANCODE_RSHIFT,false); guest.expect({{tg50Key(4,0),false}});
    physical(SDL_SCANCODE_Q,false); guest.expect({{tg50Key(2,1),false}});
    physical(SDL_SCANCODE_LALT,true); physical(SDL_SCANCODE_RALT,true);
    guest.expect({{tg50Key(6,0),true},{tg50Key(7,0),true}});
    physical(SDL_SCANCODE_LCTRL,true); physical(SDL_SCANCODE_RCTRL,true);
    guest.expect({{tg50Key(5,0),true}});
    physical(SDL_SCANCODE_LCTRL,false); guest.expect({});
    SDL_Event lost{}; lost.type=SDL_WINDOWEVENT; lost.window.event=SDL_WINDOWEVENT_FOCUS_LOST;
    input.HandleEvent(lost);
    guest.expect({{tg50Key(5,0),false},{tg50Key(6,0),false},{tg50Key(7,0),false}});
    physical(SDL_SCANCODE_RCTRL,false); physical(SDL_SCANCODE_LALT,false); physical(SDL_SCANCODE_RALT,false);
    guest.expect({}); assert(!input.PressedButtons());
    // Physical arrows move the keyboard cursor, controller scancode0 keeps the rocker.
    physical(SDL_SCANCODE_DOWN,true); physical(SDL_SCANCODE_DOWN,false);
    guest.expect({{tg50Key(6,6),true},{tg50Key(6,6),false}});
    SDL_Event controller{}; controller.type=SDL_KEYDOWN; controller.key.keysym.sym=SDLK_DOWN;
    input.HandleEvent(controller); controller.type=SDL_KEYUP; input.HandleEvent(controller);
    guest.expect({{keyIdDown,true},{keyIdDown,false}});
    // A pointer and physical keyboard can own the same switch independently.
    // Q's centre in window pixels.
    const auto& art=deviceControls(DeviceArt::tg50);
    SDL_Rect q{};
    for(size_t i=0;i<art.count;++i)if(art.buttons[i].key==tg50Key(2,1))q=deviceButtonRect(art,art.buttons[i],320,320);
    auto pointer = [&](Uint32 type) {
        SDL_Event e{}; e.type=type; e.button.button=SDL_BUTTON_LEFT;
        e.button.x=q.x+q.w/2; e.button.y=q.y+q.h/2; input.HandleEvent(e);
    };
    physical(SDL_SCANCODE_Q,true); guest.expect({{tg50Key(2,1),true}});
    pointer(SDL_MOUSEBUTTONDOWN); guest.expect({});
    physical(SDL_SCANCODE_Q,false); guest.expect({});
    pointer(SDL_MOUSEBUTTONUP); guest.expect({{tg50Key(2,1),false}});
    pointer(SDL_MOUSEBUTTONDOWN); guest.expect({{tg50Key(2,1),true}});
    physical(SDL_SCANCODE_Q,true); guest.expect({});
    pointer(SDL_MOUSEBUTTONUP); guest.expect({});
    physical(SDL_SCANCODE_Q,false); guest.expect({{tg50Key(2,1),false}});
    auto finger = [&](Uint32 type, SDL_FingerID id, int x, int y) {
        SDL_Event e{}; e.type=type; e.tfinger.type=type; e.tfinger.touchId=7;
        // Below the LCD, x and y-320 are strip units, scaled to the window like the drawing.
        const DeviceControlTransform t(art,320,{});
        const float wx=y<320 ? x+38 : t.left+x*t.scale,wy=y<320 ? y : 320+(y-320)*t.scale;
        e.tfinger.fingerId=id; e.tfinger.x=(wx+0.5f)/358; e.tfinger.y=(wy+0.5f)/(320+deviceControlsHeight(art));
        input.HandleEvent(e);
    };
    finger(SDL_FINGERDOWN,1,85,485); guest.expect({{tg50Key(6,0),true}});
    finger(SDL_FINGERDOWN,2,20,384); guest.expect({{tg50Key(2,1),true}});
    // SDL's duplicate mouse copy must not replace the first finger's modifier.
    SDL_Event duplicate{}; duplicate.type=SDL_MOUSEBUTTONDOWN;
    duplicate.button.which=SDL_TOUCH_MOUSEID; duplicate.button.button=SDL_BUTTON_LEFT;
    duplicate.button.x=q.x+q.w/2; duplicate.button.y=q.y+q.h/2; input.HandleEvent(duplicate);
    guest.expect({});
    finger(SDL_FINGERUP,2,20,384); guest.expect({{tg50Key(2,1),false}});
    finger(SDL_FINGERUP,1,85,485); guest.expect({{tg50Key(6,0),false}});
    finger(SDL_FINGERDOWN,3,40,520); guest.expect({{tg50Key(4,0),true}});
    physical(SDL_SCANCODE_LSHIFT,true); guest.expect({});
    finger(SDL_FINGERUP,3,40,520); guest.expect({});
    physical(SDL_SCANCODE_LSHIFT,false); guest.expect({{tg50Key(4,0),false}});
    finger(SDL_FINGERDOWN,4,40,520); finger(SDL_FINGERDOWN,5,20,384);
    guest.expect({{tg50Key(4,0),true},{tg50Key(2,1),true}});
    input.HandleEvent(lost);
    guest.expect({{tg50Key(4,0),false},{tg50Key(2,1),false}});
    finger(SDL_FINGERUP,4,40,520); finger(SDL_FINGERUP,5,20,384); guest.expect({});
    finger(SDL_FINGERDOWN,6,20,384); guest.expect({{tg50Key(2,1),true}});
    SDL_Event resize{}; resize.type=SDL_WINDOWEVENT; resize.window.event=SDL_WINDOWEVENT_SIZE_CHANGED;
    input.HandleEvent(resize); guest.expect({{tg50Key(2,1),false}});
    finger(SDL_FINGERDOWN,7,20,384); guest.expect({{tg50Key(2,1),true}});
    input.SetRotation(Rotation::portrait_180); guest.expect({{tg50Key(2,1),false}});
    input.SetRotation(Rotation::portrait_0);
    finger(SDL_FINGERDOWN,8,100,100); guest.pen(true,100,100);
    finger(SDL_FINGERDOWN,9,120,120); guest.noPen();
    finger(SDL_FINGERUP,9,120,120); guest.noPen();
    finger(SDL_FINGERUP,8,100,100); guest.pen(false);
    // An attached infrared keyboard owns host typing; screen keys keep their matrix route.
    guest.attached=true; guest.events.clear();
    physical(SDL_SCANCODE_A,true); physical(SDL_SCANCODE_A,false);
    guest.expect({});
    assert((guest.events==std::vector<std::pair<uint8_t,bool>>{{0x1c,true},{0x1c,false}}));
}

static void firmwarePowerInput() {
    Guest guest(deviceTypeE2);
    guest.powerSupported=false;
    auto display=guest.display();
    TouchInput input(&guest,1,display,Rotation::portrait_0);
    SDL_Event event{};
    event.type=SDL_KEYDOWN; event.key.keysym.sym=SDLK_ESCAPE;
    input.HandleEvent(event); guest.expect({});
    event.type=SDL_KEYUP; input.HandleEvent(event); guest.expect({});
    guest.powerSupported=true;
    event.type=SDL_KEYDOWN; input.HandleEvent(event); guest.expect({{keyIdPower,true}});
    event.type=SDL_KEYUP; input.HandleEvent(event); guest.expect({{keyIdPower,false}});
    const char* path="build/firmware-power.replay";
    { std::ofstream replay(path); replay << "0 key-down power\n1 key-up power\n2 key-down hard1\n3 key-up hard1\n"; }
    InputReplay replay;
    std::string error;
    assert(replay.Load(path,320,440,error));
    guest.powerSupported=false;
    replay.Dispatch(10,guest,[](const char*,bool&) {return false;});
    guest.expect({{keyIdHard1,true},{keyIdHard1,false}});
    std::remove(path);
}


// Zodiac art: no board yet, so its two arrangements, hit areas, stick, held and released input and
// pressed drawing are checked on a stand-in guest.
struct ZodiacGuest : Guest {
    ZodiacGuest() : Guest(deviceTypeZodiac2) {setDisplay({480,320,0,160});}
    std::vector<DeviceStick> sticks;
    void AnalogStick(float x,float y) override {sticks.push_back({x,y,x!=0 || y!=0});}
    DeviceStick lastStick() {assert(!sticks.empty());auto s=sticks.back();sticks.clear();return s;}
    void noStick() {assert(sticks.empty());}
};
struct ZodiacHandler : SdlEventHandler {
    using SdlEventHandler::SdlEventHandler;
    bool DirectTouch(SDL_TouchID) const override {return true;}
};
// The PEGA-GC10 on the TG50: below in place of the keyboard, around as a grip either side of the
// screen. Every pad key appears once per arrangement, hits at its centre and not in the gaps, and
// darkens or moves while held; the app row and side tab only show below.
// The jog tab with the game controller: left of the pad in portrait (keyboard shown or not), and
// hidden, upright left of the left grip, or turned under or over the screen in landscape.
static void clieGamepadJog(const char* directory) {
    const auto& p=deviceControls(DeviceArt::tg50,true);
    const KeyId jogKeys[]={keyIdJogUp,keyIdJogPress,keyIdJogDown,keyIdBack};
    auto rectOf=[&](KeyId k,const DeviceControlView& view) {
        for(size_t i=0;i<p.count;++i)if(p.buttons[i].key==k && deviceControlShown(p.buttons[i],view))
            return deviceButtonRect(p,p.buttons[i],320,320,view);
        return SDL_Rect{0,0,0,0};
    };
    auto centreHits=[&](const DeviceControlView& view) {
        for(size_t i=0;i<p.count;++i) {
            const auto& b=p.buttons[i];
            if(!deviceControlShown(b,view))continue;
            const auto r=deviceButtonRect(p,b,320,320,view);
            const KeyId at=deviceControlAt(p,320,320,r.x+r.w/2,r.y+r.h/2,view);
            if(at!=b.key)std::fprintf(stderr,"jog view key %d at %d,%d hits %d\n",b.key,r.x+r.w/2,r.y+r.h/2,at);
            assert(at==b.key);
        }
    };
    // Portrait: left of the pad, the strip narrowed to make room as left of the keyboard.
    for(bool keyboard:{true,false}) {
        auto view=deviceControlView(keyboard,JogPlacement::keyboard);view.gamepad=true;
        assert(deviceSideTabBelowScreen(p,view) && deviceScreenLeft(p,view)==0 && deviceScreenTop(p,view)==0);
        assert(deviceControlsWidth(p,320,view)==320);
        const DeviceControlTransform t(p,320,view);
        assert(t.left==38 && std::fabs(t.scale-282.f/320)<1e-5f);
        for(KeyId k:jogKeys) {
            const auto r=rectOf(k,view);
            assert(r.w>0 && r.x>=0 && r.x+r.w<=38 && r.y>=320 && r.y+r.h<=320+deviceControlsHeight(p,320,view));
        }
        // Every pad key is right of the tab.
        for(int k=keyIdPadUp;k<=keyIdPadHold;++k)assert(rectOf(KeyId(k),view).x>=38);
        centreHits(view);
        // Left of screen and hidden stay as they were.
        auto screen=deviceControlView(keyboard,JogPlacement::screen);screen.gamepad=true;
        assert(!deviceSideTabBelowScreen(p,screen) && deviceScreenLeft(p,screen)==38 && deviceControlsWidth(p,320,screen)==358);
        auto hidden=deviceControlView(keyboard,JogPlacement::hidden);hidden.gamepad=true;
        assert(deviceScreenLeft(p,hidden)==0 && rectOf(keyIdJogPress,hidden).w==0);
    }
    // Landscape: the landscape choice decides, whatever the portrait one.
    JogLandscape parsed;
    assert(parseJogLandscape("hidden",parsed) && parsed==JogLandscape::hidden);
    assert(parseJogLandscape("beside",parsed) && parsed==JogLandscape::beside);
    assert(parseJogLandscape("under",parsed) && parsed==JogLandscape::under);
    assert(parseJogLandscape("over",parsed) && parsed==JogLandscape::over && !parseJogLandscape("left",parsed));
    {
        DisplayChange change;std::string error;
        assert(parseDisplayChange("jog-landscape=under",true,change,error) && change.jogLandscape==JogLandscape::under && !change.jog);
        DisplaySettings settings;
        assert(settings.jogLandscape==JogLandscape::beside);
        settings.Apply(change);assert(settings.jogLandscape==JogLandscape::under);
        DisplayChange later;assert(parseDisplayChange("jog=keyboard jog-landscape=over",true,later,error));
        change.Merge(later);assert(change.jogLandscape==JogLandscape::over && change.jog==JogPlacement::keyboard);
        assert(!parseDisplayChange("jog-landscape=left",true,change,error));
        assert(!parseDisplayChange("jog-landscape=under",false,change,error));
    }
    for(auto jog:{JogLandscape::hidden,JogLandscape::beside,JogLandscape::under,JogLandscape::over}) {
        auto view=deviceControlView(true,JogPlacement::hidden);
        view.gamepad=true;view.arrangement=DeviceControlArrangement::around;view.jogLandscape=jog;
        const bool beside=jog==JogLandscape::beside,turned=jog==JogLandscape::under || jog==JogLandscape::over;
        assert(deviceJogLandscape(p,view)==jog);
        assert(deviceControlsWidth(p,320,view)==(beside ? 658 : 620));
        assert(deviceControlsHeight(p,320,view)==(turned ? 38 : 0));
        assert(deviceScreenLeft(p,view)==(beside ? 188 : 150));
        assert(deviceScreenTop(p,view)==(jog==JogLandscape::over ? 38 : 0));
        // The grips keep their size: every pad key the same size as with the tab hidden.
        auto plain=view;plain.jogLandscape=JogLandscape::hidden;
        for(int k=keyIdPadUp;k<=keyIdPadHold;++k) {
            const auto a=rectOf(KeyId(k),view),b=rectOf(KeyId(k),plain);
            assert(a.w==b.w && a.h==b.h && a.x==b.x+(beside ? 38 : 0) && a.y==b.y+(turned ? 19 : 0));
        }
        centreHits(view);
        if(jog==JogLandscape::hidden) {
            for(KeyId k:jogKeys)assert(rectOf(k,view).w==0);
            continue;
        }
        const auto up=rectOf(keyIdJogUp,view),press=rectOf(keyIdJogPress,view),down=rectOf(keyIdJogDown,view),back=rectOf(keyIdBack,view);
        for(auto r:{up,press,down,back}) {
            if(beside)assert(r.x>=0 && r.x+r.w<=38 && r.y>=0 && r.y+r.h<=320);
            else {
                // Between the grips, in the bar's rows.
                assert(r.x>=150 && r.x+r.w<=470);
                if(jog==JogLandscape::under)assert(r.y>=320 && r.y+r.h<=358);
                else assert(r.y>=0 && r.y+r.h<=38);
            }
        }
        if(turned) {
            // Turned: jog up on the left, then the wheel (wider than tall), jog down and Back, on one row.
            assert(up.x+up.w<=press.x && press.x+press.w<=down.x && down.x+down.w<=back.x);
            assert(press.w>press.h && up.y==down.y && up.h==30 && up.w==26);
            // Hits follow the turn: past the gaps either side of the wheel along the bar is jog up
            // and down, the gaps and past the bar's ends are nothing.
            const int cy=press.y+press.h/2;
            assert(deviceControlAt(p,320,320,press.x+2,cy,view)==keyIdJogPress);
            assert(deviceControlAt(p,320,320,press.x-3,cy,view)==keyInvalid);
            assert(deviceControlAt(p,320,320,press.x-9,cy,view)==keyIdJogUp);
            assert(deviceControlAt(p,320,320,press.x+press.w+8,cy,view)==keyIdJogDown);
            assert(deviceControlAt(p,320,320,up.x-6,cy,view)==keyInvalid);
            assert(deviceControlAt(p,320,320,press.x+press.w/2,jog==JogLandscape::under ? 318 : 39,view)==keyInvalid);
        } else {
            assert(up.y+up.h<=press.y && press.y+press.h<=down.y && down.y+down.h<=back.y && press.h>press.w);
            assert(deviceControlAt(p,320,320,40,press.y+press.h/2,view)!=keyIdJogPress);
        }
        // The pen lands on the moved screen, and a click on the wheel presses it.
        {
            Guest guest(deviceTypeTG50);guest.setDisplay({320,320,0,224});auto display=guest.display();
            TouchInput input(&guest,1,display,Rotation::portrait_0,view);
            auto pointer=[&](Uint32 type,int x,int y) {
                SDL_Event e{};e.type=type;e.button.button=SDL_BUTTON_LEFT;e.button.x=x;e.button.y=y;
                input.HandleEvent(e);
            };
            const int top=deviceScreenTop(p,view),left=deviceScreenLeft(p,view);
            pointer(SDL_MOUSEBUTTONDOWN,left,top);guest.pen(true,0,0);
            pointer(SDL_MOUSEBUTTONUP,left,top);guest.pen(false);
            pointer(SDL_MOUSEBUTTONDOWN,left+319,top+319);guest.pen(true,319,319);
            pointer(SDL_MOUSEBUTTONUP,left+319,top+319);guest.pen(false);
            for(auto [x,y]:{std::pair<int,int>{left,top-1},{left,top+320},{left-1,top}}) {
                pointer(SDL_MOUSEBUTTONDOWN,x,y);guest.noPen();guest.expect({});
                pointer(SDL_MOUSEBUTTONUP,x,y);guest.noPen();guest.expect({});
            }
            const auto wheel=rectOf(keyIdJogPress,view);
            pointer(SDL_MOUSEBUTTONDOWN,wheel.x+wheel.w/2,wheel.y+wheel.h/2);guest.noPen();guest.expect({{keyIdJogPress,true}});
            pointer(SDL_MOUSEBUTTONUP,wheel.x+wheel.w/2,wheel.y+wheel.h/2);guest.noPen();guest.expect({{keyIdJogPress,false}});
        }
        // Drawn: the screen stays clear, each jog key darkens when held.
        const float scale=2;
        const int w=int(deviceControlsWidth(p,320,view)*scale),h=int((320+deviceControlsHeight(p,320,view))*scale);
        auto* surface=SDL_CreateRGBSurfaceWithFormat(0,w,h,32,SDL_PIXELFORMAT_RGBA32);
        auto* renderer=SDL_CreateSoftwareRenderer(surface);assert(surface && renderer);
        auto draw=[&](DeviceKeyMask pressed) {
            SDL_SetRenderDrawColor(renderer,255,0,255,255);SDL_RenderClear(renderer);
            drawDeviceSidebar(renderer,p,320,320,scale,pressed,view);
            drawDeviceControls(renderer,p,320,320,scale,pressed,view);
            SDL_RenderPresent(renderer);
        };
        draw(0);
        const int top=deviceScreenTop(p,view),left=deviceScreenLeft(p,view);
        for(int y:{top+1,top+160,top+318})for(int x:{left+1,left+160,left+318})
            assert(readPixel(surface,int(x*scale),int(y*scale)).g==0);
        // Nothing left undrawn round the screen.
        for(int y=0;y<h;y+=7)for(int x=0;x<w;x+=7) {
            const bool onScreen=x>=left*scale && x<(left+320)*scale && y>=top*scale && y<(top+320)*scale;
            if(!onScreen)assert(readPixel(surface,x,y).g>0);
        }
        const char* names[]={"hidden","beside","under","over"};
        if(directory)assert(IMG_SavePNG(surface,(std::string(directory)+"/clie-gamepad-landscape-jog-"+names[int(jog)]+".png").c_str())==0);
        for(KeyId k:jogKeys) {
            const auto r=rectOf(k,view);
            const int cx=int((r.x+r.w*0.5f)*scale),cy=int((r.y+r.h*0.5f)*scale);
            // Off the chevron: a quarter in along the key's short side.
            const int px=turned ? cx : int((r.x+r.w*0.25f)*scale),py=turned ? int((r.y+r.h*0.25f)*scale) : cy;
            draw(0);const int idle=brightness(readPixel(surface,px,py));
            draw(deviceKeyBit(k));const int held=brightness(readPixel(surface,px,py));
            if(!(held<idle-12))std::fprintf(stderr,"jog key %d (%s) at %d,%d: idle %d held %d\n",k,names[int(jog)],px,py,idle,held);
            assert(held<idle-12);
        }
        SDL_DestroyRenderer(renderer);SDL_FreeSurface(surface);
    }
}

// The Zodiac's default controller map on one controller's reading, which keeps its axis keys' state.
static GamepadInput zodiacGamepadInput(PadReading& pad) {
    const auto map=controllerDefaults(*deviceProfile5(deviceTypeZodiac2));
    return gamepadInput(map,padKeysHeld(pad),pad.leftX,pad.leftY,true,false);
}

static void zodiacRightStick() {
    PadReading pad;
    auto down=[&](int rightY) {pad.rightY=int16_t(rightY);return (zodiacGamepadInput(pad).keys&deviceKeyBit(keyIdHard1))!=0;};
    assert(!down(16384));
    assert(down(16385));
    assert(down(12000) && down(11500));
    assert(!down(11000));
    assert(!down(12000));
    assert(down(20000) && !down(0));
    // Without held state the press point alone decides.
    pad.rightY=12000;pad.axisHeld=0;
    assert(!(zodiacGamepadInput(pad).keys&deviceKeyBit(keyIdHard1)));
}

static void clieGamepad() {
    const auto& p=deviceControls(DeviceArt::tg50,true);
    const auto& plain=deviceControls(DeviceArt::tg50,false);
    assert(&p!=&plain && plain.panelWidth==0 && p.panelWidth==150 && p.panelHeight==320 && p.keyboardHeight==0);
    assert(&deviceControls(DeviceArt::tg50)==&plain);
    {
        DeviceControlView v;v.gamepad=true;
        assert(&deviceControls(deviceTypeTG50,v)==&p);
        v.gamepad=false;
        assert(&deviceControls(deviceTypeTG50,v)==&plain);
    }
    for(size_t i=0;i<plain.count;++i)assert(!clieGamepadKey(plain.buttons[i].key));
    DeviceControlView below=deviceControlView(true,JogPlacement::screen);
    DeviceControlView around=below;around.arrangement=DeviceControlArrangement::around;
    assert(deviceControlsWidth(p,320,around)==620 && deviceControlsHeight(p,320,around)==0 && deviceScreenLeft(p,around)==150);
    // Below, the pad takes the keyboard's place: the same size as the TG50 with its keyboard shown.
    assert(deviceControlsWidth(p,320,below)==358 && deviceControlsHeight(p,320,below)==deviceControlsHeight(plain,320,below));
    for(auto view:{below,around}) {
        const bool side=view.arrangement==DeviceControlArrangement::around;
        int seen[keyIdCount]={};
        for(size_t i=0;i<p.count;++i) {
            const auto& b=p.buttons[i];
            if(!deviceControlShown(b,view))continue;
            ++seen[b.key];
            if(side)assert(clieGamepadKey(b.key));
            if(!clieGamepadKey(b.key))continue;
            const auto r=deviceButtonRect(p,b,320,320,view);
            assert(deviceControlAt(p,320,320,r.x+r.w/2,r.y+r.h/2,view)==b.key);
            // Past a round key's hit circle, or its dish, is not that key.
            if(b.key!=keyIdPadHold) {
                const float reach=(b.shape.w>0 ? b.shape.w*0.5f+std::hypot(b.bounds.x+b.bounds.w*0.5f-b.shape.x-b.shape.w*0.5f,
                                                                           b.bounds.y+b.bounds.h*0.5f-b.shape.y-b.shape.h*0.5f)
                                                : deviceGamepadHitRadius(b))*float(r.w)/b.bounds.w+2;
                assert(deviceControlAt(p,320,320,int(r.x+r.w*0.5f-reach),int(r.y+r.h*0.5f-reach),view)!=b.key);
                assert(deviceControlAt(p,320,320,int(r.x+r.w*0.5f+reach),int(r.y+r.h*0.5f+reach),view)!=b.key);
            }
            // Right panel keys sit past the screen, left ones before it.
            if(side)assert(r.x+r.w<=150 || r.x>=470);
        }
        for(int k=keyIdPadUp;k<=keyIdPadHold;++k)assert(seen[k]==1);
        // Home, Menu, X and Y each own a whole circle 46 units across under the screen, 42 in the
        // grips: 10 and 9 mm on a 6.8" 1080x2460 phone, where a unit is about 0.22 mm either way.
        for(size_t i=0;i<p.count;++i) {
            const auto& b=p.buttons[i];
            if(!deviceControlShown(b,view) || (b.key!=keyIdPadHome && b.key!=keyIdPadMenu && b.key!=keyIdPadX && b.key!=keyIdPadY))continue;
            // Points round the key's centre in strip units, taken to window pixels as the hit test does.
            const DeviceControlTransform t(p,320,view);
            const SDL_Point offset=side ? deviceAroundOffset(p,b,320,320) : SDL_Point{0,0};
            const float reach=(side ? 21 : 23)-0.8f;
            assert(deviceGamepadHitRadius(b)>=(side ? 21 : 23));
            for(int step=0;step<32;++step) {
                const float a=float(M_PI)*step/16;
                const float ux=b.bounds.x+b.bounds.w*0.5f+std::cos(a)*reach,uy=b.bounds.y+b.bounds.h*0.5f+std::sin(a)*reach;
                const float wx=side ? offset.x+ux/p.unit : t.left+ux*t.scale,wy=side ? offset.y+uy/p.unit : 320+t.top+uy*t.scale;
                const KeyId at=deviceControlAt(p,320,320,int(std::lround(wx-0.5f)),int(std::lround(wy-0.5f)),view);
                if(at!=b.key)std::fprintf(stderr,"pad key %d side %d angle step %d hits %d\n",b.key,int(side),step,at);
                assert(at==b.key);
            }
        }
        // Between the arrows is no key.
        auto rectOf=[&](KeyId k) {
            for(size_t i=0;i<p.count;++i)if(p.buttons[i].key==k && deviceControlShown(p.buttons[i],view))return deviceButtonRect(p,p.buttons[i],320,320,view);
            assert(false);return SDL_Rect{};
        };
        // The arrows fill their dish round a dead middle, a thumb on a diagonal holds both arrows
        // either side of it, and A and B fill theirs.
        const auto u=rectOf(keyIdPadUp),d=rectOf(keyIdPadDown);
        const float ux=u.x+u.w*0.5f,dcy=(u.y+u.h*0.5f+d.y+d.h*0.5f)*0.5f,R=(d.y-u.y)*0.5f+21*float(u.w)/28;
        assert(deviceControlAt(p,320,320,int(ux),int(dcy),view)==keyInvalid);
        const KeyId round[]={keyIdPadUp,keyIdPadRight,keyIdPadDown,keyIdPadLeft};
        for(int k=0;k<4;++k) {
            const float a=float(M_PI)*(k*0.5f-0.25f);
            KeyId also=keyInvalid;
            const KeyId at=deviceControlAt(p,320,320,int(ux+std::cos(a)*R*0.6f),int(dcy+std::sin(a)*R*0.6f),view,&also);
            const KeyId one=round[k],two=round[(k+1)%4];
            if(!((at==one && also==two) || (at==two && also==one)))std::fprintf(stderr,"diag k %d side %d at %d also %d want %d %d ux %g dcy %g R %g u %d,%d,%d,%d\n",k,int(side),at,also,one,two,ux,dcy,R,u.x,u.y,u.w,u.h);
            assert((at==one && also==two) || (at==two && also==one));
        }
        auto dishFilled=[&](float cx,float cy,float r,float middle,std::initializer_list<KeyId> keys) {
            for(float y=cy-r;y<=cy+r;y+=1)for(float x=cx-r;x<=cx+r;x+=1) {
                const float e=std::hypot(x+0.5f-cx,y+0.5f-cy);
                if(e>r-1.5f || e<middle+1.5f)continue;
                const KeyId at=deviceControlAt(p,320,320,int(x),int(y),view);
                assert(std::find(keys.begin(),keys.end(),at)!=keys.end());
            }
        };
        dishFilled(ux,dcy,R,R*deviceGamepadDeadMiddle,{keyIdPadUp,keyIdPadDown,keyIdPadLeft,keyIdPadRight});
        const auto a=rectOf(keyIdPadA),bb=rectOf(keyIdPadB);
        dishFilled((a.x+a.w*0.5f+bb.x+bb.w*0.5f)*0.5f,(a.y+a.h*0.5f+bb.y+bb.h*0.5f)*0.5f,R,0,{keyIdPadA,keyIdPadB});
        assert(seen[keyIdJogPress]==(side ? 0 : 1) && seen[keyIdHard1]==(side ? 0 : 1));
    }
    // Drawn at scale 2: each held key darkens at its lower middle, the Hold knob moves.
    const char* directory=std::getenv("FROND_CLIE_GAMEPAD_SCREENSHOT_DIR");
    for(auto view:{below,around}) {
        const bool side=view.arrangement==DeviceControlArrangement::around;
        const float scale=2;
        const int w=int(deviceControlsWidth(p,320,view)*scale),h=int((320+deviceControlsHeight(p,320,view))*scale);
        auto* surface=SDL_CreateRGBSurfaceWithFormat(0,w,h,32,SDL_PIXELFORMAT_RGBA32);
        auto* renderer=SDL_CreateSoftwareRenderer(surface);assert(surface && renderer);
        auto draw=[&](DeviceKeyMask pressed) {
            SDL_SetRenderDrawColor(renderer,255,0,255,255);SDL_RenderClear(renderer);
            drawDeviceSidebar(renderer,p,320,320,scale,pressed,view);
            drawDeviceControls(renderer,p,320,320,scale,pressed,view);
            SDL_RenderPresent(renderer);
        };
        const std::string name=std::string("clie-gamepad-")+(side ? "landscape" : "portrait");
        draw(0);
        assert(readPixel(surface,int((deviceScreenLeft(p,view)+160)*scale),int(160*scale)).g==0);
        if(directory)assert(IMG_SavePNG(surface,(std::string(directory)+"/"+name+".png").c_str())==0);
        for(size_t i=0;i<p.count;++i) {
            const auto& b=p.buttons[i];
            if(!deviceControlShown(b,view) || !clieGamepadKey(b.key))continue;
            const auto r=deviceButtonRect(p,b,320,320,view);
            const int cx=int((r.x+r.w*(b.key==keyIdPadHold ? 0.85f : 0.3f))*scale),cy=int((r.y+r.h*0.7f)*scale);
            draw(0);const int idle=brightness(readPixel(surface,cx,cy));
            draw(deviceKeyBit(b.key));const int held=brightness(readPixel(surface,cx,cy));
            // The Hold knob slides over the dark track; the keys sink and darken.
            const bool changed=b.key==keyIdPadHold ? held>idle+12 : held<idle-12;
            if(!changed)std::fprintf(stderr,"pad key %d at %d,%d: idle %d held %d\n",b.key,cx,cy,idle,held);
            assert(changed);
        }
        if(directory) {
            draw(deviceKeyBit(keyIdPadUp)|deviceKeyBit(keyIdPadA)|deviceKeyBit(keyIdPadX)|deviceKeyBit(keyIdPadHome)|deviceKeyBit(keyIdPadHold));
            assert(IMG_SavePNG(surface,(std::string(directory)+"/"+name+"-held.png").c_str())==0);
        }
        SDL_DestroyRenderer(renderer);SDL_FreeSurface(surface);
    }
    // A close-up of the pad at scale 5 under the screen, idle.
    if(directory) {
        const float scale=5;
        const int w=int(deviceControlsWidth(p,320,below)*scale),h=int((320+deviceControlsHeight(p,320,below))*scale);
        auto* surface=SDL_CreateRGBSurfaceWithFormat(0,w,h,32,SDL_PIXELFORMAT_RGBA32);
        auto* renderer=SDL_CreateSoftwareRenderer(surface);assert(surface && renderer);
        SDL_SetRenderDrawColor(renderer,255,0,255,255);SDL_RenderClear(renderer);
        drawDeviceSidebar(renderer,p,320,320,scale,0,below);
        drawDeviceControls(renderer,p,320,320,scale,0,below);
        SDL_RenderPresent(renderer);
        assert(IMG_SavePNG(surface,(std::string(directory)+"/clie-gamepad-portrait-5x.png").c_str())==0);
        SDL_DestroyRenderer(renderer);SDL_FreeSurface(surface);
    }    clieGamepadJog(directory);
}

static void zodiacControls() {
    const auto* profile=deviceProfile5(deviceTypeZodiac2);
    assert(profile && profile->frontend.available && profile->board==DeviceBoard5::imx1Zodiac);
    assert(deviceArt("tapwave-zodiac-2")==DeviceArt::zodiac);
    const auto& p=deviceControls(deviceTypeZodiac2);
    assert(p.style==DeviceControlStyle::zodiac && p.panelWidth==150 && p.width==480);
    DeviceControlView below,around;around.arrangement=DeviceControlArrangement::around;
    assert(deviceControlsWidth(p,480,below)==480 && deviceControlsHeight(p,480,below)==200 && !deviceScreenLeft(p,below));
    assert(deviceControlsWidth(p,480,around)==780 && deviceControlsHeight(p,480,around)==0 && deviceScreenLeft(p,around)==150);
    // Older devices keep their strip whatever the arrangement says.
    for(auto art:{DeviceArt::tx,DeviceArt::e2,DeviceArt::tg50}) {
        const auto& o=deviceControls(art);
        assert(deviceControlsWidth(o,320,around)==deviceControlsWidth(o,320,below));
        assert(deviceControlsHeight(o,320,around)==deviceControlsHeight(o,320,below));
        assert(deviceControlViewForWindow(o,below,2400,1080).arrangement==DeviceControlArrangement::below);
    }
    // The arrangement follows the window's shape alone: landscape or square around, portrait below,
    // and around with no window to fit, as for a fixed desktop window.
    auto chosen=[&](DeviceControlView from,int w,int h) {return deviceControlViewForWindow(p,from,w,h).arrangement;};
    for(auto from:{below,around}) {
        assert(chosen(from,2400,1080)==DeviceControlArrangement::around);
        assert(chosen(from,1200,1000)==DeviceControlArrangement::around);
        assert(chosen(from,1280,800)==DeviceControlArrangement::around);
        assert(chosen(from,1000,1000)==DeviceControlArrangement::around);
        assert(chosen(from,1080,2400)==DeviceControlArrangement::below);
        assert(chosen(from,800,1280)==DeviceControlArrangement::below);
        assert(chosen(from,1000,1001)==DeviceControlArrangement::below);
        assert(chosen(from,0,0)==DeviceControlArrangement::around);
    }
    // Every real control in both arrangements; no five-way.
    for(auto section:{DeviceControlSection::below,DeviceControlSection::around}) {
        std::vector<KeyId> keys;int sticks=0;
        for(size_t i=0;i<p.count;++i) if(p.buttons[i].section==section) {
            if(p.buttons[i].icon==DeviceControlIcon::stick) ++sticks; else keys.push_back(p.buttons[i].key);
        }
        std::sort(keys.begin(),keys.end());
        const std::vector<KeyId> expected{keyIdHard1,keyIdHard2,keyIdHard3,keyIdHard4,keyIdPower,keyIdHome,
                                          keyIdFunction,keyIdTriggerLeft,keyIdTriggerRight,keyIdBluetooth};
        assert(keys==expected && sticks==1);
    }
    for(size_t i=0;i<p.count;++i) {
        assert(p.buttons[i].key<keyIdUp || p.buttons[i].key>keyIdSelect);
        // The stick's entry carries its press; Action keys are named by place, not A to D.
        assert((p.buttons[i].icon==DeviceControlIcon::stick)==(p.buttons[i].key==keyIdStickPress));
        if(p.buttons[i].icon==DeviceControlIcon::action) assert(std::strstr(p.buttons[i].label,"action button"));
    }
    static_assert(keyIdStickPress>=64,"a key past the old 64-bit mask");
    auto rectOf=[&](KeyId key,const DeviceControlView& view,int sw,int sh) {
        for(size_t i=0;i<p.count;++i) if(p.buttons[i].key==key && deviceControlShown(p.buttons[i],view))
            return deviceButtonRect(p,p.buttons[i],sw,sh,view);
        assert(false);return SDL_Rect{};
    };
    // Both arrangements at the shown LCD's size for 0/180 (480x320) and 90/270 (320x480).
    for(auto [sw,sh]:{std::pair{480,320},std::pair{320,480}})
    for(auto view:{below,around}) {
        const bool side=view.arrangement==DeviceControlArrangement::around;
        const int width=deviceControlsWidth(p,sw,view),height=sh+deviceControlsHeight(p,sw,view);
        assert(width==(side ? sw+300 : sw));
        if(!side) assert(deviceControlsHeight(p,sw,view)==(sw==480 ? 200 : 134));
        std::vector<SDL_Rect> shown;std::vector<bool> shownActions;
        for(size_t i=0;i<p.count;++i) {
            const auto& b=p.buttons[i];if(!deviceControlShown(b,view))continue;
            const auto r=deviceButtonRect(p,b,sw,sh,view);
            // Inside the window and off the LCD: in a side panel, or under the screen.
            assert(r.x>=0 && r.y>=0 && r.x+r.w<=width && r.y+r.h<=height);
            if(side) assert(r.x+r.w<=150 || r.x>=150+sw); else assert(r.y>=sh);
            // Scaled to 320 wide the smallest keys stay a usable size.
            assert(std::min(r.w,r.h)>=(sw==480 ? 24 : 16));
            // The Action keys' bounds meet at their tips; they hit by quarter of their recess.
            for(size_t j=0;j<shown.size();++j)
                assert(!SDL_HasIntersection(&r,&shown[j]) || (b.icon==DeviceControlIcon::action && shownActions[j]));
            shown.push_back(r);shownActions.push_back(b.icon==DeviceControlIcon::action);
            const int cx=r.x+r.w/2,cy=r.y+r.h/2;
            if(b.icon==DeviceControlIcon::stick) {
                assert(deviceControlAt(p,sw,sh,cx,cy,view)==keyInvalid && deviceStickGrab(r,cx+0.5f,cy+0.5f));
                assert(deviceStickKnobAt(r,cx+0.5f,cy+0.5f) && !deviceStickKnobAt(r,r.x+r.w*0.5f,r.y+2.f));
                const auto full=deviceStickAt(r,cx+r.w*2.f,cy+0.5f);
                assert(full.held && std::fabs(full.x-1)<1e-4f && std::fabs(full.y)<0.01f);
                const auto half=deviceStickAt(r,r.x+r.w*0.5f,r.y+r.h*0.5f-r.w*deviceStickTravel*0.5f);
                assert(std::fabs(half.x)<1e-4f && std::fabs(half.y+0.5f)<1e-4f);
            } else {
                assert(deviceControlAt(p,sw,sh,cx,cy,view)==b.key);
                // Action keys miss at their outer corners, past the recess.
                if(b.icon==DeviceControlIcon::action) {
                    // The bounds' corner farthest from the recess's centre, in window pixels.
                    const float rx=b.shape.x+b.shape.w*0.5f,ry=b.shape.y+b.shape.h*0.5f;
                    const bool far=std::fabs(b.bounds.x-rx)>std::fabs(b.bounds.x+b.bounds.w-rx);
                    const bool low=std::fabs(b.bounds.y-ry)<std::fabs(b.bounds.y+b.bounds.h-ry);
                    assert(deviceControlAt(p,sw,sh,far ? r.x : r.x+r.w-1,low ? r.y+r.h-1 : r.y,view)==keyInvalid);
                }
            }
        }
        const SDL_Rect stick=deviceStickRect(p,sw,sh,view);
        assert(shown.size()==11 && stick.w>0);
        // The middle of the Action diamond is a gap; Bottom is hard1 and Top hard4.
        const auto a=rectOf(keyIdHard1,view,sw,sh),d=rectOf(keyIdHard4,view,sw,sh);
        assert(a.y>d.y && deviceControlAt(p,sw,sh,a.x+a.w/2,(a.y+d.y+d.h)/2,view)==keyInvalid);
        const auto fn=rectOf(keyIdFunction,view,sw,sh),home=rectOf(keyIdHome,view,sw,sh);
        const auto tl=rectOf(keyIdTriggerLeft,view,sw,sh),tr=rectOf(keyIdTriggerRight,view,sw,sh);
        // Power above Function above Home in one column in both arrangements, power above the stick's middle.
        const auto power=rectOf(keyIdPower,view,sw,sh);
        assert(power.y+power.h<=fn.y && fn.y+fn.h<=home.y && std::abs(power.x-fn.x)<=1 && std::abs(home.x-fn.x)<=1);
        assert(power.y>=tl.y+tl.h && power.y+power.h<=stick.y+stick.h/2);
        assert(deviceControlAt(p,sw,sh,power.x,power.y,view)==keyInvalid);
        // Bluetooth is round, on the diamond's side, above its middle and under the trigger.
        const auto bt=rectOf(keyIdBluetooth,view,sw,sh),right=rectOf(keyIdHard2,view,sw,sh);
        assert(std::abs(bt.w-bt.h)<=1 && deviceControlAt(p,sw,sh,bt.x,bt.y,view)==keyInvalid);
        assert(bt.y>=tr.y+tr.h && bt.y+bt.h<=right.y && bt.x>=fn.x+fn.w);
        if(side) {
            // Left panel top to bottom: trigger, power, stick, Function, Home; the right panel has the
            // trigger, Bluetooth and the diamond. The triggers stay at the top of a taller panel and the
            // rest are centred on it.
            const int top=(sh-320)/2;
            assert(tl.y==8 && tr.y==8 && tr.x>=150+sw);
            assert(stick.x+stick.w<=150 && fn.x+fn.w<=150 && home.x+home.w<=150);
            assert(tl.y+tl.h<=stick.y && stick.y+stick.h<=fn.y && stick.y==76+top && home.y==258+top);
            for(KeyId k:{keyIdHard1,keyIdHard2,keyIdHard3,keyIdHard4,keyIdBluetooth}) assert(rectOf(k,view,sw,sh).x>=150+sw);
        } else {
            // Under the screen: Function and Home between the stick and the diamond.
            const auto left=rectOf(keyIdHard3,view,sw,sh);
            assert(fn.x>=stick.x+stick.w && home.x>=stick.x+stick.w);
            assert(fn.x+fn.w<=left.x && home.x+home.w<=left.x);
        }
    }

    // Input on a stand-in guest, around the screen at scale 1.
    ZodiacGuest guest;auto display=guest.display();
    ZodiacHandler input(&guest,1.f,display,Rotation::portrait_0,around);
    input.SetDirectCapture(false);
    auto centre=[&](KeyId key,const DeviceControlView& view) {
        for(size_t i=0;i<p.count;++i) if(p.buttons[i].key==key && deviceControlShown(p.buttons[i],view)) {
            const auto r=deviceButtonRect(p,p.buttons[i],480,320,view);return std::pair<int,int>{r.x+r.w/2,r.y+r.h/2};
        }
        assert(false);return std::pair<int,int>{};
    };
    auto pointer=[&](Uint32 type,int x,int y) {
        SDL_Event e{};e.type=type;
        if(type==SDL_MOUSEMOTION) {e.motion.x=x;e.motion.y=y;} else {e.button.button=SDL_BUTTON_LEFT;e.button.x=x;e.button.y=y;}
        input.HandleEvent(e);
    };
    auto finger=[&](Uint32 type,SDL_FingerID id,int x,int y,int w,int h) {
        SDL_Event e{};e.type=type;e.tfinger.type=type;e.tfinger.touchId=9;e.tfinger.fingerId=id;
        e.tfinger.x=(x+0.5f)/w;e.tfinger.y=(y+0.5f)/h;input.HandleEvent(e);
    };
    auto keyEvent=[&](SDL_Keycode k,bool down) {
        SDL_Event e{};e.type=down ? SDL_KEYDOWN : SDL_KEYUP;e.key.keysym.sym=k;input.HandleEvent(e);
    };
    for(KeyId k:{keyIdHard1,keyIdHard2,keyIdHard3,keyIdHard4,keyIdPower,keyIdHome,keyIdFunction,keyIdTriggerLeft,keyIdTriggerRight,keyIdBluetooth}) {
        const auto [x,y]=centre(k,around);
        pointer(SDL_MOUSEBUTTONDOWN,x,y);guest.expect({{k,true}});assert(input.PressedButtons()==deviceKeyBit(k));
        pointer(SDL_MOUSEBUTTONUP,x,y);guest.expect({{k,false}});guest.noPen();
    }
    // The pointer holds the stick and keeps full deflection off the well; letting go centres it.
    const SDL_Rect well=deviceStickRect(p,480,320,around);
    const int sx=well.x+well.w/2,sy=well.y+well.h/2;
    pointer(SDL_MOUSEBUTTONDOWN,sx,sy);auto st=guest.lastStick();
    assert(input.Stick().held && std::fabs(st.x)<0.05f && std::fabs(st.y)<0.05f);
    pointer(SDL_MOUSEMOTION,sx+200,sy);st=guest.lastStick();assert(std::fabs(st.x-1)<0.01f && std::fabs(st.y)<0.01f);
    pointer(SDL_MOUSEMOTION,sx,sy-int(well.w*deviceStickTravel/2));st=guest.lastStick();
    assert(std::fabs(st.x)<0.05f && std::fabs(st.y+0.5f)<0.05f);
    pointer(SDL_MOUSEBUTTONUP,sx,sy);st=guest.lastStick();
    assert(st.x==0 && st.y==0 && !input.Stick().held);guest.expect({});guest.noPen();
    // A tap on the knob pushes the stick in; a drag from it or a press off the knob doesn't.
    pointer(SDL_MOUSEBUTTONDOWN,sx,sy);st=guest.lastStick();assert(st.x==0 && st.y==0 && input.Stick().held);
    pointer(SDL_MOUSEMOTION,sx+1,sy);guest.noStick();
    pointer(SDL_MOUSEBUTTONUP,sx+1,sy);guest.expect({{keyIdStickPress,true},{keyIdStickPress,false}});
    st=guest.lastStick();assert(st.x==0 && st.y==0 && !input.Stick().held);
    pointer(SDL_MOUSEBUTTONDOWN,sx,sy);guest.lastStick();
    pointer(SDL_MOUSEMOTION,sx+30,sy);st=guest.lastStick();assert(st.x>0.5f);
    pointer(SDL_MOUSEMOTION,sx,sy);st=guest.lastStick();assert(std::fabs(st.x)<0.05f);
    pointer(SDL_MOUSEBUTTONUP,sx,sy);guest.lastStick();guest.expect({});
    pointer(SDL_MOUSEBUTTONDOWN,sx,well.y+3);st=guest.lastStick();assert(st.y<-0.9f);
    pointer(SDL_MOUSEBUTTONUP,sx,well.y+3);guest.lastStick();guest.expect({});
    finger(SDL_FINGERDOWN,7,sx,sy,780,320);guest.lastStick();
    finger(SDL_FINGERUP,7,sx,sy,780,320);guest.expect({{keyIdStickPress,true},{keyIdStickPress,false}});guest.lastStick();
    finger(SDL_FINGERDOWN,8,sx,sy,780,320);guest.lastStick();
    finger(SDL_FINGERMOTION,8,sx,sy+40,780,320);st=guest.lastStick();assert(st.y>0.9f);
    finger(SDL_FINGERUP,8,sx,sy,780,320);guest.lastStick();guest.expect({});
    // F10 holds it in until let go, drawn pressed; a tap meanwhile doesn't press it again.
    keyEvent(SDLK_F10,true);guest.expect({{keyIdStickPress,true}});assert(input.PressedButtons()==deviceKeyBit(keyIdStickPress));
    pointer(SDL_MOUSEBUTTONDOWN,sx,sy);pointer(SDL_MOUSEBUTTONUP,sx,sy);guest.sticks.clear();guest.expect({});
    keyEvent(SDLK_F10,false);guest.expect({{keyIdStickPress,false}});
    // Enter presses the centre too, as the Zodiac has no Select.
    keyEvent(SDLK_RETURN,true);guest.expect({{keyIdStickPress,true}});
    keyEvent(SDLK_RETURN,false);guest.expect({{keyIdStickPress,false}});
    // The LCD sits between the panels.
    pointer(SDL_MOUSEBUTTONDOWN,150,0);guest.pen(true,0,0);pointer(SDL_MOUSEBUTTONUP,150,0);guest.pen(false);
    pointer(SDL_MOUSEBUTTONDOWN,629,319);guest.pen(true,479,319);pointer(SDL_MOUSEBUTTONUP,629,319);guest.pen(false);
    pointer(SDL_MOUSEBUTTONDOWN,149,160);guest.noPen();guest.expect({});pointer(SDL_MOUSEBUTTONUP,149,160);
    // Several fingers: the stick, a trigger and an Action key at once; focus loss lets all go.
    const auto [rx,ry]=centre(keyIdTriggerRight,around);const auto [ax,ay]=centre(keyIdHard2,around);
    finger(SDL_FINGERDOWN,1,sx,sy,780,320);guest.lastStick();
    finger(SDL_FINGERDOWN,2,rx,ry,780,320);finger(SDL_FINGERDOWN,3,ax,ay,780,320);
    guest.expect({{keyIdTriggerRight,true},{keyIdHard2,true}});
    finger(SDL_FINGERMOTION,1,sx-100,sy+100,780,320);st=guest.lastStick();
    assert(st.x<-0.6f && st.y>0.6f && std::fabs(std::hypot(st.x,st.y)-1)<0.01f);
    assert(input.PressedButtons()==(deviceKeyBit(keyIdTriggerRight)|deviceKeyBit(keyIdHard2)));
    // Releasing one contact leaves the other key and the deflected stick held.
    finger(SDL_FINGERUP,3,ax,ay,780,320);guest.expect({{keyIdHard2,false}});guest.noStick();
    assert(input.PressedButtons()==deviceKeyBit(keyIdTriggerRight));
    assert(input.Stick().held && input.Stick().x<-0.6f && input.Stick().y>0.6f);
    finger(SDL_FINGERDOWN,3,ax,ay,780,320);guest.expect({{keyIdHard2,true}});guest.noStick();
    // A second finger on the well doesn't take the stick from the first.
    finger(SDL_FINGERDOWN,4,sx,sy,780,320);guest.noStick();guest.expect({});
    SDL_Event lost{};lost.type=SDL_WINDOWEVENT;lost.window.event=SDL_WINDOWEVENT_FOCUS_LOST;input.HandleEvent(lost);
    guest.expect({{keyIdTriggerRight,false},{keyIdHard2,false}});st=guest.lastStick();
    assert(st.x==0 && st.y==0 && !input.Stick().held && !input.PressedButtons());
    for(SDL_FingerID id:{1,2,3,4}) finger(SDL_FINGERUP,id,0,0,780,320);
    guest.expect({});guest.noStick();
    // Arrow keys stand in for the stick, not a five-way; F7 to F9 are Function and the triggers.
    keyEvent(SDLK_RIGHT,true);st=guest.lastStick();assert(st.x==1 && st.y==0);
    keyEvent(SDLK_UP,true);st=guest.lastStick();assert(std::fabs(st.x-0.7071f)<1e-3f && std::fabs(st.y+0.7071f)<1e-3f);
    keyEvent(SDLK_RIGHT,false);st=guest.lastStick();assert(st.x==0 && st.y==-1);
    keyEvent(SDLK_UP,false);st=guest.lastStick();assert(st.x==0 && st.y==0);guest.expect({});
    keyEvent(SDLK_F7,true);keyEvent(SDLK_F8,true);keyEvent(SDLK_F9,true);keyEvent(SDLK_F6,true);keyEvent(SDLK_F10,true);
    guest.expect({{keyIdFunction,true},{keyIdTriggerLeft,true},{keyIdTriggerRight,true},{keyIdHome,true},{keyIdStickPress,true}});
    input.HandleEvent(lost);
    guest.expect({{keyIdHome,false},{keyIdFunction,false},{keyIdTriggerLeft,false},{keyIdTriggerRight,false},{keyIdStickPress,false}});
    guest.noStick();
    {SDL_Event e{};e.type=SDL_WINDOWEVENT;e.window.event=SDL_WINDOWEVENT_FOCUS_GAINED;input.HandleEvent(e);}
    guest.expect({});guest.noStick();
    // A game controller, as the mapping alone and through the handler's events.
    {
        PadReading s;
        assert(zodiacGamepadInput(s).keys==0 && zodiacGamepadInput(s).stick==DeviceStick{});
        const std::pair<PadKey,KeyId> buttons[]={{PadKey::a,keyIdHard1},{PadKey::b,keyIdHard2},
            {PadKey::x,keyIdHard3},{PadKey::y,keyIdHard4},{PadKey::leftShoulder,keyIdTriggerLeft},
            {PadKey::rightShoulder,keyIdTriggerRight},{PadKey::leftStick,keyIdStickPress},
            {PadKey::start,keyIdHome},{PadKey::guide,keyIdHome},{PadKey::back,keyIdFunction}};
        DeviceKeyMask all=0;
        for(const auto& [button,key]:buttons) {
            PadReading one;one.buttons=uint32_t(1)<<int(button);
            assert(zodiacGamepadInput(one).keys==deviceKeyBit(key) && !zodiacGamepadInput(one).stick.held);
            s.buttons|=uint32_t(1)<<int(button);all|=deviceKeyBit(key);
        }
        assert(zodiacGamepadInput(s).keys==all);
        // The right stick: the Action keys by place past half travel, nothing short of it.
        auto right=[](int x,int y) {PadReading g;g.rightX=int16_t(x);g.rightY=int16_t(y);return zodiacGamepadInput(g);};
        assert(right(16384,0).keys==0 && right(32767,0).keys==deviceKeyBit(keyIdHard2) && !right(32767,0).stick.held);
        assert(right(-32768,0).keys==deviceKeyBit(keyIdHard3) && right(0,-32768).keys==deviceKeyBit(keyIdHard4));
        assert(right(0,32767).keys==deviceKeyBit(keyIdHard1));
        assert(right(32767,32767).keys==(deviceKeyBit(keyIdHard1)|deviceKeyBit(keyIdHard2)));
        // Every key the controller sends is on the Zodiac's bar, and none is Bluetooth or power.
        for(unsigned k=1;k<keyIdCount;++k) if(all&deviceKeyBit(KeyId(k))) assert(zodiacControlFor(KeyId(k))>=0);
        assert(!(all&(deviceKeyBit(keyIdBluetooth)|deviceKeyBit(keyIdPower))));
        // The stick: at rest near the centre, full at the ends of each axis and in the corners.
        auto at=[](int x,int y) {PadReading g;g.leftX=int16_t(x);g.leftY=int16_t(y);return zodiacGamepadInput(g).stick;};
        assert(!at(3000,-2000).held && at(3000,-2000).x==0 && at(3000,-2000).y==0);
        assert(at(32767,0).held && at(32767,0).x==1 && at(32767,0).y==0);
        assert(at(-32768,0).x==-1 && at(0,32767).y==1 && at(0,-32768).y==-1);
        assert(at(32767,-32768).x==1 && at(32767,-32768).y==-1);
        const auto half=at(16384,0),small=at(4200,0);
        assert(half.x>0.4f && half.x<0.5f && half.y==0 && small.held && small.x>0 && small.x<0.02f);
        // The d-pad is full travel on its axis and wins over the left stick there.
        auto dpad=[](int dx,int dy,int x=0,int y=0) {
            PadReading g;g.leftX=int16_t(x);g.leftY=int16_t(y);
            if(dx) g.buttons|=uint32_t(1)<<int(dx<0 ? PadKey::dpadLeft : PadKey::dpadRight);
            if(dy) g.buttons|=uint32_t(1)<<int(dy<0 ? PadKey::dpadUp : PadKey::dpadDown);
            return zodiacGamepadInput(g).stick;
        };
        assert(dpad(-1,0).held && dpad(-1,0).x==-1 && dpad(-1,0).y==0);
        assert(dpad(1,0).x==1 && dpad(0,-1).y==-1 && dpad(0,1).y==1);
        assert(dpad(-1,0,32767,32767).x==-1 && dpad(-1,0,32767,32767).y==1);
        // A full push reaches the machine's whole travel.
        assert(zodiacStickOffset(at(32767,0).x)==511 && zodiacStickOffset(at(0,-32768).y)==-511);
    }
    auto padButton=[&](int button,bool down,int which=0) {
        SDL_Event e{};e.type=down ? SDL_CONTROLLERBUTTONDOWN : SDL_CONTROLLERBUTTONUP;e.cbutton.which=which;e.cbutton.button=Uint8(button);input.HandleEvent(e);
    };
    auto padAxis=[&](int axis,int value,int which=0) {
        SDL_Event e{};e.type=SDL_CONTROLLERAXISMOTION;e.caxis.which=which;e.caxis.axis=Uint8(axis);e.caxis.value=Sint16(value);input.HandleEvent(e);
    };
    for(auto [button,key]:{std::pair{SDL_CONTROLLER_BUTTON_A,keyIdHard1},{SDL_CONTROLLER_BUTTON_B,keyIdHard2},
                           {SDL_CONTROLLER_BUTTON_X,keyIdHard3},{SDL_CONTROLLER_BUTTON_Y,keyIdHard4},
                           {SDL_CONTROLLER_BUTTON_LEFTSHOULDER,keyIdTriggerLeft},{SDL_CONTROLLER_BUTTON_RIGHTSHOULDER,keyIdTriggerRight},
                           {SDL_CONTROLLER_BUTTON_LEFTSTICK,keyIdStickPress},{SDL_CONTROLLER_BUTTON_START,keyIdHome},
                           {SDL_CONTROLLER_BUTTON_GUIDE,keyIdHome},{SDL_CONTROLLER_BUTTON_BACK,keyIdFunction}}) {
        padButton(button,true);guest.expect({{key,true}});assert(input.PressedButtons()==deviceKeyBit(key));
        padButton(button,false);guest.expect({{key,false}});assert(!input.PressedButtons());
    }
    // The d-pad drives the stick to full travel and lets go again.
    padButton(SDL_CONTROLLER_BUTTON_DPAD_UP,true);st=guest.lastStick();assert(st.x==0 && st.y==-1);
    padButton(SDL_CONTROLLER_BUTTON_DPAD_LEFT,true);st=guest.lastStick();assert(st.x==-1 && st.y==-1);
    padButton(SDL_CONTROLLER_BUTTON_DPAD_UP,false);padButton(SDL_CONTROLLER_BUTTON_DPAD_LEFT,false);
    st=guest.lastStick();assert(st.x==0 && st.y==0 && !input.Stick().held);guest.expect({});
    // The last direction pressed on an axis wins, and letting go of the other doesn't change it.
    padButton(SDL_CONTROLLER_BUTTON_DPAD_LEFT,true);padButton(SDL_CONTROLLER_BUTTON_DPAD_RIGHT,true);
    st=guest.lastStick();assert(st.x==1 && st.y==0);
    padButton(SDL_CONTROLLER_BUTTON_DPAD_LEFT,false);assert(input.Stick().x==1);
    padButton(SDL_CONTROLLER_BUTTON_DPAD_RIGHT,false);st=guest.lastStick();assert(st.x==0 && st.y==0);
    // Two controllers: either one's d-pad counts. A d-pad let go while the left stick is pushed gives the stick back.
    padButton(SDL_CONTROLLER_BUTTON_DPAD_DOWN,true,1);st=guest.lastStick();assert(st.x==0 && st.y==1);
    padButton(SDL_CONTROLLER_BUTTON_DPAD_LEFT,true,2);st=guest.lastStick();assert(st.x==-1 && st.y==1);
    padAxis(SDL_CONTROLLER_AXIS_LEFTX,32767,2);guest.noStick();
    padButton(SDL_CONTROLLER_BUTTON_DPAD_LEFT,false,2);st=guest.lastStick();assert(st.x==1 && st.y==1);
    padButton(SDL_CONTROLLER_BUTTON_DPAD_DOWN,false,1);st=guest.lastStick();assert(st.x==1 && st.y==0);
    padAxis(SDL_CONTROLLER_AXIS_LEFTX,0,2);st=guest.lastStick();assert(st.x==0 && st.y==0);guest.expect({});
    // The right stick past half travel holds the Action key that way, by place, and never moves the stick.
    padAxis(SDL_CONTROLLER_AXIS_RIGHTX,16000);guest.expect({});
    padAxis(SDL_CONTROLLER_AXIS_RIGHTX,32767);guest.expect({{keyIdHard2,true}});
    padAxis(SDL_CONTROLLER_AXIS_RIGHTX,-32768);guest.expect({{keyIdHard2,false},{keyIdHard3,true}});
    padAxis(SDL_CONTROLLER_AXIS_RIGHTX,0);padAxis(SDL_CONTROLLER_AXIS_RIGHTY,-20000);guest.expect({{keyIdHard3,false},{keyIdHard4,true}});
    padAxis(SDL_CONTROLLER_AXIS_RIGHTY,20000);guest.expect({{keyIdHard1,true},{keyIdHard4,false}});
    padAxis(SDL_CONTROLLER_AXIS_RIGHTY,0);guest.expect({{keyIdHard1,false}});guest.noStick();
    // Controllers follow the desktop app being in front as well as the window's own focus.
    input.HandleEvent(lost);guest.expect({});
    padButton(SDL_CONTROLLER_BUTTON_A,true);guest.expect({});padButton(SDL_CONTROLLER_BUTTON_A,false);
    input.SetAppActive(true);guest.expect({});
    padButton(SDL_CONTROLLER_BUTTON_A,true);guest.expect({{keyIdHard1,true}});
    input.HandleEvent(lost);guest.expect({{keyIdHard1,false}});
    padButton(SDL_CONTROLLER_BUTTON_A,false);padButton(SDL_CONTROLLER_BUTTON_A,true);guest.expect({{keyIdHard1,true}});
    input.SetAppActive(false);guest.expect({{keyIdHard1,false}});assert(!input.PressedButtons());
    padButton(SDL_CONTROLLER_BUTTON_A,false);padButton(SDL_CONTROLLER_BUTTON_A,true);guest.expect({});
    padButton(SDL_CONTROLLER_BUTTON_A,false);
    {SDL_Event e{};e.type=SDL_WINDOWEVENT;e.window.event=SDL_WINDOWEVENT_FOCUS_GAINED;input.HandleEvent(e);}
    guest.expect({});
    // The trigger axes do nothing.
    padAxis(SDL_CONTROLLER_AXIS_TRIGGERLEFT,32767);guest.expect({});guest.noStick();
    // Start and Guide together hold Home once, and a key held on the keyboard too stays down until both let go.
    padButton(SDL_CONTROLLER_BUTTON_START,true);padButton(SDL_CONTROLLER_BUTTON_GUIDE,true);guest.expect({{keyIdHome,true}});
    padButton(SDL_CONTROLLER_BUTTON_START,false);guest.expect({});padButton(SDL_CONTROLLER_BUTTON_GUIDE,false);guest.expect({{keyIdHome,false}});
    padButton(SDL_CONTROLLER_BUTTON_A,true);keyEvent(SDLK_F1,true);guest.expect({{keyIdHard1,true}});
    padButton(SDL_CONTROLLER_BUTTON_A,false);guest.expect({});assert(input.PressedButtons()==deviceKeyBit(keyIdHard1));
    keyEvent(SDLK_F1,false);guest.expect({{keyIdHard1,false}});
    // A new map applies at once: a key held under the old one moves to its new button.
    {
        const ControllerMap defaults=input.GetControllerMap();
        ControllerMap moved=defaults;moved.assign(PalmKey::app2,PadKey::a);
        padButton(SDL_CONTROLLER_BUTTON_A,true);guest.expect({{keyIdHard1,true}});
        input.SetControllerMap(moved);guest.expect({{keyIdHard1,false},{keyIdHard2,true}});
        input.SetControllerMap(ControllerMap{});guest.expect({{keyIdHard2,false}});
        padButton(SDL_CONTROLLER_BUTTON_A,false);guest.expect({});
        input.SetControllerMap(defaults);guest.expect({});
    }
    // The map's stick: right moves the Zodiac's stick instead of pressing the Action keys, none leaves it to the d-pad.
    {
        const ControllerMap defaults=input.GetControllerMap();
        ControllerMap right=defaults;right.setStick(PadStick::right);
        input.SetControllerMap(right);guest.expect({});
        padAxis(SDL_CONTROLLER_AXIS_RIGHTX,32767);st=guest.lastStick();assert(st.x==1 && st.y==0);guest.expect({});
        padAxis(SDL_CONTROLLER_AXIS_LEFTY,32767);guest.noStick();
        padAxis(SDL_CONTROLLER_AXIS_RIGHTX,0);st=guest.lastStick();assert(st.x==0 && st.y==0 && !input.Stick().held);
        padAxis(SDL_CONTROLLER_AXIS_LEFTY,0);
        // One axis at a time: X from the right stick's X upside down, Y from the left stick's Y.
        ControllerMap custom=defaults;custom.setStickAxis(false,PadAxis::rightX,true);
        input.SetControllerMap(custom);guest.expect({});
        padAxis(SDL_CONTROLLER_AXIS_RIGHTX,32767);st=guest.lastStick();assert(st.x==-1 && st.y==0);guest.expect({});
        padAxis(SDL_CONTROLLER_AXIS_LEFTX,32767);guest.noStick();
        padAxis(SDL_CONTROLLER_AXIS_LEFTY,-32768);st=guest.lastStick();assert(st.x==-1 && st.y==-1);
        padAxis(SDL_CONTROLLER_AXIS_LEFTY,0);padAxis(SDL_CONTROLLER_AXIS_RIGHTX,0);st=guest.lastStick();assert(!input.Stick().held);
        padAxis(SDL_CONTROLLER_AXIS_LEFTX,0);
        ControllerMap none=defaults;none.setStick(PadStick::none);
        input.SetControllerMap(none);
        padAxis(SDL_CONTROLLER_AXIS_LEFTX,32767);guest.noStick();
        padButton(SDL_CONTROLLER_BUTTON_DPAD_UP,true);st=guest.lastStick();assert(st.x==0 && st.y==-1);
        padButton(SDL_CONTROLLER_BUTTON_DPAD_UP,false);st=guest.lastStick();assert(!input.Stick().held);
        padAxis(SDL_CONTROLLER_AXIS_LEFTX,0);
        input.SetControllerMap(defaults);guest.expect({});guest.noStick();
    }
    // The controller's stick over its range; it wins over the arrow keys and the pointer wins over it.
    padAxis(SDL_CONTROLLER_AXIS_LEFTX,32767);st=guest.lastStick();assert(st.x==1 && st.y==0 && input.Stick().held);
    padAxis(SDL_CONTROLLER_AXIS_LEFTY,-32768);st=guest.lastStick();assert(st.x==1 && st.y==-1);
    padAxis(SDL_CONTROLLER_AXIS_LEFTX,0);st=guest.lastStick();assert(st.x==0 && st.y==-1);
    keyEvent(SDLK_RIGHT,true);guest.noStick();
    pointer(SDL_MOUSEBUTTONDOWN,sx,well.y+well.h-3);st=guest.lastStick();assert(st.y>0.9f);
    pointer(SDL_MOUSEBUTTONUP,sx,well.y+well.h-3);st=guest.lastStick();assert(st.x==0 && st.y==-1);
    padAxis(SDL_CONTROLLER_AXIS_LEFTY,1000);st=guest.lastStick();assert(st.x==1 && st.y==0);
    keyEvent(SDLK_RIGHT,false);st=guest.lastStick();assert(st.x==0 && st.y==0 && !input.Stick().held);
    // Focus loss and a controller pulled out let go of what it held.
    padButton(SDL_CONTROLLER_BUTTON_B,true);padAxis(SDL_CONTROLLER_AXIS_LEFTX,-32768);guest.expect({{keyIdHard2,true}});guest.lastStick();
    input.HandleEvent(lost);guest.expect({{keyIdHard2,false}});st=guest.lastStick();assert(st.x==0 && st.y==0 && !input.PressedButtons());
    padButton(SDL_CONTROLLER_BUTTON_B,false);guest.expect({});
    // A stick still pushed when focus returns is read in full again, not only the axis moved next.
    {SDL_Event e{};e.type=SDL_WINDOWEVENT;e.window.event=SDL_WINDOWEVENT_FOCUS_GAINED;input.HandleEvent(e);}
    st=guest.lastStick();assert(st.x==-1 && std::fabs(st.y)<0.05f && input.Stick().held);guest.expect({});
    padAxis(SDL_CONTROLLER_AXIS_LEFTX,0);st=guest.lastStick();assert(st.x==0 && st.y==0 && !input.Stick().held);
    padAxis(SDL_CONTROLLER_AXIS_LEFTX,-32768);padAxis(SDL_CONTROLLER_AXIS_LEFTY,32767);guest.lastStick();
    input.HandleEvent(lost);st=guest.lastStick();assert(st.x==0 && st.y==0);
    {SDL_Event e{};e.type=SDL_WINDOWEVENT;e.window.event=SDL_WINDOWEVENT_FOCUS_GAINED;input.HandleEvent(e);}
    st=guest.lastStick();assert(st.x==-1 && st.y==1);
    padAxis(SDL_CONTROLLER_AXIS_LEFTX,0);padAxis(SDL_CONTROLLER_AXIS_LEFTY,0);guest.lastStick();
    // Two controllers share the device: a button is down while either holds it, and pulling one out
    // lets go of only its own.
    padButton(SDL_CONTROLLER_BUTTON_A,true,1);guest.expect({{keyIdHard1,true}});
    padButton(SDL_CONTROLLER_BUTTON_B,true,2);guest.expect({{keyIdHard2,true}});
    {SDL_Event e{};e.type=SDL_CONTROLLERDEVICEREMOVED;e.cdevice.which=2;input.HandleEvent(e);}
    guest.expect({{keyIdHard2,false}});assert(input.PressedButtons()==deviceKeyBit(keyIdHard1));
    padButton(SDL_CONTROLLER_BUTTON_A,true,2);guest.expect({});
    padButton(SDL_CONTROLLER_BUTTON_A,false,2);guest.expect({});assert(input.PressedButtons()==deviceKeyBit(keyIdHard1));
    padButton(SDL_CONTROLLER_BUTTON_A,false,1);guest.expect({{keyIdHard1,false}});assert(!input.PressedButtons());
    // The stick follows the pad moved last, and falls back to the other when that one is at rest.
    padAxis(SDL_CONTROLLER_AXIS_LEFTX,32767,1);st=guest.lastStick();assert(st.x==1);
    padAxis(SDL_CONTROLLER_AXIS_LEFTY,-32768,2);st=guest.lastStick();assert(st.x==0 && st.y==-1);
    padAxis(SDL_CONTROLLER_AXIS_LEFTY,0,2);st=guest.lastStick();assert(st.x==1 && st.y==0);
    {SDL_Event e{};e.type=SDL_CONTROLLERDEVICEREMOVED;e.cdevice.which=1;input.HandleEvent(e);}
    st=guest.lastStick();assert(st.x==0 && st.y==0);
    {SDL_Event e{};e.type=SDL_CONTROLLERDEVICEREMOVED;e.cdevice.which=2;input.HandleEvent(e);}
    guest.noStick();
    padButton(SDL_CONTROLLER_BUTTON_Y,true);padAxis(SDL_CONTROLLER_AXIS_LEFTY,32767);guest.expect({{keyIdHard4,true}});guest.lastStick();
    {SDL_Event e{};e.type=SDL_CONTROLLERDEVICEREMOVED;e.cdevice.which=0;input.HandleEvent(e);}
    guest.expect({{keyIdHard4,false}});st=guest.lastStick();assert(st.x==0 && st.y==0 && !input.PressedButtons());
    keyEvent(SDLK_F7,true);keyEvent(SDLK_F8,true);keyEvent(SDLK_F9,true);keyEvent(SDLK_F6,true);keyEvent(SDLK_F10,true);
    guest.expect({{keyIdFunction,true},{keyIdTriggerLeft,true},{keyIdTriggerRight,true},{keyIdHome,true},{keyIdStickPress,true}});
    // Changing arrangement lets go of the pointer and fingers on the old one; keyboard keys stay
    // held until their key-up or focus loss.
    keyEvent(SDLK_LEFT,true);guest.lastStick();
    pointer(SDL_MOUSEBUTTONDOWN,sx,sy);guest.lastStick();
    input.SetView(below,1.f);
    // The pointer lets go and the held arrow key takes the stick.
    st=guest.lastStick();assert(st.x==-1 && st.y==0);guest.expect({});
    assert(input.PressedButtons()==(deviceKeyBit(keyIdHome)|deviceKeyBit(keyIdFunction)|deviceKeyBit(keyIdTriggerLeft)|
                                    deviceKeyBit(keyIdTriggerRight)|deviceKeyBit(keyIdStickPress)));
    input.HandleEvent(lost);
    guest.expect({{keyIdHome,false},{keyIdFunction,false},{keyIdTriggerLeft,false},{keyIdTriggerRight,false},
                  {keyIdStickPress,false}});
    st=guest.lastStick();assert(st.x==0 && st.y==0 && !input.PressedButtons());
    // Below the screen at scale 2: the stick, keys and the LCD's corners.
    input.SetView(below,2.f);guest.noStick();
    const SDL_Rect low=deviceStickRect(p,480,320,below);
    pointer(SDL_MOUSEBUTTONDOWN,2*(low.x+low.w/2),2*(low.y+low.h/2));guest.lastStick();
    pointer(SDL_MOUSEMOTION,2*(low.x+low.w/2),2*(low.y+low.h+40));st=guest.lastStick();assert(std::fabs(st.y-1)<0.01f);
    pointer(SDL_MOUSEBUTTONUP,0,0);st=guest.lastStick();assert(st.x==0 && st.y==0);
    const auto [bx,by]=centre(keyIdHard3,below);
    pointer(SDL_MOUSEBUTTONDOWN,2*bx,2*by);guest.expect({{keyIdHard3,true}});pointer(SDL_MOUSEBUTTONUP,2*bx,2*by);guest.expect({{keyIdHard3,false}});
    pointer(SDL_MOUSEBUTTONDOWN,959,639);guest.pen(true,479,319);pointer(SDL_MOUSEBUTTONUP,959,639);guest.pen(false);
    pointer(SDL_MOUSEBUTTONDOWN,959,641);guest.noPen();pointer(SDL_MOUSEBUTTONUP,959,641);
    // The TX has no Function or triggers, and its arrows stay the five-way.
    Guest tx(deviceTypeTX);auto txDisplay=tx.display();
    SdlEventHandler txInput(&tx,1.f,txDisplay,Rotation::portrait_0);
    for(SDL_Keycode k:{SDLK_F7,SDLK_F8,SDLK_F9,SDLK_F10}) {SDL_Event e{};e.type=SDL_KEYDOWN;e.key.keysym.sym=k;txInput.HandleEvent(e);}
    tx.expect({});
    // A game controller presses the TX's keys by Android's defaults: A is Select, and the left stick
    // isn't mapped, so it never moves a stick the TX hasn't got.
    {SDL_Event e{};e.type=SDL_CONTROLLERBUTTONDOWN;e.cbutton.button=SDL_CONTROLLER_BUTTON_A;txInput.HandleEvent(e);tx.expect({{keyIdSelect,true}});}
    {SDL_Event e{};e.type=SDL_CONTROLLERBUTTONUP;e.cbutton.button=SDL_CONTROLLER_BUTTON_A;txInput.HandleEvent(e);tx.expect({{keyIdSelect,false}});}
    {SDL_Event e{};e.type=SDL_CONTROLLERAXISMOTION;e.caxis.axis=SDL_CONTROLLER_AXIS_LEFTX;e.caxis.value=32767;txInput.HandleEvent(e);tx.expect({});}
    {SDL_Event e{};e.type=SDL_KEYDOWN;e.key.keysym.sym=SDLK_RIGHT;txInput.HandleEvent(e);tx.expect({{keyIdRight,true}});}
    // At 90 and 270 the shown LCD is 320x480: keys, the stick and its press follow it in both arrangements.
    for(auto rotation:{Rotation::landscape_90,Rotation::landscape_270})
    for(auto view:{around,below}) {
        ZodiacGuest turned;auto turnedDisplay=turned.display();
        ZodiacHandler sideways(&turned,1.f,turnedDisplay,rotation,view);sideways.SetDirectCapture(false);
        auto press=[&](Uint32 type,int x,int y) {
            SDL_Event e{};e.type=type;
            if(type==SDL_MOUSEMOTION) {e.motion.x=x;e.motion.y=y;} else {e.button.button=SDL_BUTTON_LEFT;e.button.x=x;e.button.y=y;}
            sideways.HandleEvent(e);
        };
        for(KeyId k:{keyIdHard1,keyIdHard2,keyIdHard3,keyIdHard4,keyIdHome,keyIdFunction,keyIdTriggerLeft,keyIdTriggerRight,keyIdBluetooth}) {
            const auto r=rectOf(k,view,320,480);
            press(SDL_MOUSEBUTTONDOWN,r.x+r.w/2,r.y+r.h/2);turned.expect({{k,true}});
            press(SDL_MOUSEBUTTONUP,r.x+r.w/2,r.y+r.h/2);turned.expect({{k,false}});turned.noPen();
        }
        const SDL_Rect w=deviceStickRect(p,320,480,view);
        const int wx=w.x+w.w/2,wy=w.y+w.h/2;
        press(SDL_MOUSEBUTTONDOWN,wx,wy);turned.lastStick();press(SDL_MOUSEBUTTONUP,wx,wy);
        turned.expect({{keyIdStickPress,true},{keyIdStickPress,false}});turned.lastStick();
        press(SDL_MOUSEBUTTONDOWN,wx,wy);turned.lastStick();
        press(SDL_MOUSEMOTION,wx-w.w,wy);auto t=turned.lastStick();assert(std::fabs(t.x+1)<0.01f);
        press(SDL_MOUSEBUTTONUP,wx-w.w,wy);turned.lastStick();turned.expect({});
        // The LCD's corners still reach the pen, and the pixel past it doesn't.
        const int left=deviceScreenLeft(p,view);
        press(SDL_MOUSEBUTTONDOWN,left,0);turned.penInside(true);press(SDL_MOUSEBUTTONUP,left,0);turned.pen(false);
        press(SDL_MOUSEBUTTONDOWN,left+319,479);turned.penInside(true);press(SDL_MOUSEBUTTONUP,left+319,479);turned.pen(false);
        press(SDL_MOUSEBUTTONDOWN,left+320,479);turned.noPen();press(SDL_MOUSEBUTTONUP,left+320,479);
    }

    // A fitted portrait window shows the Zodiac's panel upright: the chosen rotation goes a quarter
    // further counter-clockwise. Landscape, square, unfitted windows and other devices keep it.
    assert(windowRotation(Rotation::portrait_0,true,true,1080,2400)==Rotation::landscape_90);
    assert(windowRotation(Rotation::landscape_90,true,true,1080,2400)==Rotation::portrait_180);
    assert(windowRotation(Rotation::landscape_270,true,true,1080,2400)==Rotation::portrait_0);
    assert(windowRotation(Rotation::portrait_0,true,true,2400,1080)==Rotation::portrait_0);
    assert(windowRotation(Rotation::landscape_90,true,true,1000,1000)==Rotation::landscape_90);
    assert(windowRotation(Rotation::portrait_0,true,false,1080,2400)==Rotation::portrait_0);
    assert(windowRotation(Rotation::portrait_0,true,true,0,0)==Rotation::portrait_0);
    assert(windowRotation(Rotation::portrait_0,false,true,1080,2400)==Rotation::portrait_0);
    // Following the program: the guest's orientation picks the turn, a portrait one being the panel as wired.
    assert(guestQuarterTurns(2)==0 && guestQuarterTurns(1)==1 && guestQuarterTurns(4)==2 && guestQuarterTurns(3)==3);
    assert(guestQuarterTurns(0)==-1 && guestQuarterTurns(5)==-1);
    assert(std::string(guestOrientationName(1))=="portrait" && std::string(guestOrientationName(2))=="landscape");
    assert(std::string(guestOrientationName(3))=="reverse-portrait" && std::string(guestOrientationName(4))=="reverse-landscape");
    assert(!*guestOrientationName(0));
    // The DAL logo's unturned scan (portrait) is skipped from any startup until the OS first goes landscape.
    // Sleep and wake turn the display off (scan 0) without a startup, so a portrait program stays portrait.
    {
        GuestOrientationTracker tracker;
        tracker.Restart(0);
        assert(tracker.Update(0,1)==0 && tracker.Update(1,1)==0 && tracker.Update(2,1)==2 && tracker.Update(1,1)==1);
        assert(tracker.Update(0,1)==0 && tracker.Update(1,1)==1);
        assert(tracker.Update(1,2)==0 && tracker.Update(1,2)==0 && tracker.Update(2,2)==2 && tracker.Update(1,2)==1);
        tracker.Loaded(5);
        assert(tracker.Update(1,5)==1);
    }
    // Then the window's shape adds nothing: main.cpp passes quarterTurn false.
    assert(windowRotation(Rotation(guestQuarterTurns(1)),false,true,1080,2400)==Rotation::landscape_90);
    assert(windowRotation(Rotation(guestQuarterTurns(1)),false,true,2400,1080)==Rotation::landscape_90);
    // The panel as the GPU shows it, upright in portrait and turned in landscape, and the pen on a
    // shown pixel reaching the digitizer at that panel pixel both ways.
    {
        struct PanelGuest : ZodiacGuest {
            bool FrameQuarterTurn() const override {return true;}
            uint32_t* GetPendingFrame(uint32_t& first,uint32_t& last) override {
                if(frame.empty())return nullptr;
                first=0;last=zodiacPanelHeight-1;return frame.data();
            }
        };
        PanelGuest panel;auto panelDisplay=panel.display();
        // Corner blocks of the panel in ABGR: red top left, green top right, blue bottom left.
        panel.frame.assign(zodiacPanelWidth*zodiacPanelHeight,0xff808080);
        auto block=[&](int x0,int y0,uint32_t c) {for(int y=y0;y<y0+4;++y)for(int x=x0;x<x0+4;++x)panel.frame[size_t(y)*zodiacPanelWidth+x]=c;};
        block(0,0,0xff0000ff);block(316,0,0xff00ff00);block(0,476,0xffff0000);
        for(bool upright:{true,false}) {
            const Rotation rotation=upright ? Rotation::landscape_90 : Rotation::portrait_0;
            const int sw=upright ? 320 : 480,sh=upright ? 480 : 320;
            auto* win=SDL_CreateWindow("Zodiac panel",0,0,deviceControlsWidth(p,sw,below),sh+deviceControlsHeight(p,sw,below),0);assert(win);
            {
                SdlRenderer renderer(win,&panel,1,panelDisplay,rotation,false,WindowFit::none,0,below);
                assert(renderer.Valid());renderer.Draw(true);
                int ww=0,wh=0;SDL_GetWindowSize(win,&ww,&wh);
                auto* shot=SDL_CreateRGBSurfaceWithFormat(0,ww,wh,32,SDL_PIXELFORMAT_RGBA32);
                assert(SDL_RenderReadPixels(SDL_GetRenderer(win),nullptr,shot->format->format,shot->pixels,shot->pitch)==0);
                // Panel pixel (x, y) shows at (x, y) upright and at (479 - y, x) turned.
                auto shown=[&](int x,int y) {return upright ? readPixel(shot,x,y) : readPixel(shot,479-y,x);};
                auto is=[](SDL_Color c,int r,int g,int b) {return c.r==r && c.g==g && c.b==b;};
                for(auto [x,y]:{std::pair{1,1},std::pair{2,2}}) {
                    assert(is(shown(x,y),255,0,0));assert(is(shown(318-x+1,y),0,255,0));assert(is(shown(x,478-y+1),0,0,255));
                }
                assert(is(shown(160,240),128,128,128));
                SDL_FreeSurface(shot);
            }
            SDL_DestroyWindow(win);
            ZodiacHandler input(&panel,1.f,panelDisplay,rotation,below);input.SetDirectCapture(false);
            for(auto [x,y]:{std::pair{0,0},std::pair{319,0},std::pair{0,479},std::pair{319,479},std::pair{100,300}}) {
                // A shown point for that panel pixel, and the view position the pen takes there.
                const int px=upright ? x : 479-y,py=upright ? y : x;
                SDL_Event e{};e.type=SDL_MOUSEBUTTONDOWN;e.button.button=SDL_BUTTON_LEFT;e.button.x=px;e.button.y=py;
                input.HandleEvent(e);panel.pen(true,479-y,x);
                e.type=SDL_MOUSEBUTTONUP;input.HandleEvent(e);panel.pen(false);
            }
        }
    }

    // Drawing at both LCD shapes: panels beside a magenta LCD, the strip below; each key darkens
    // where it hits, the knob moves and darkens when pushed in.
    for(auto [sw,sh]:{std::pair{480,320},std::pair{320,480}})
    for(auto view:{around,below}) {
        const bool side=view.arrangement==DeviceControlArrangement::around;
        const float scale=1.5f;
        const int w=int(deviceControlsWidth(p,sw,view)*scale),h=int((sh+deviceControlsHeight(p,sw,view))*scale);
        const std::string name=std::string("zodiac-")+(side ? "around" : "below")+(sw==480 ? "" : "-90");
        auto* surface=SDL_CreateRGBSurfaceWithFormat(0,w,h,32,SDL_PIXELFORMAT_RGBA32);
        auto* renderer=SDL_CreateSoftwareRenderer(surface);assert(surface && renderer);
        auto draw=[&](DeviceKeyMask pressed,DeviceStick stick) {
            SDL_SetRenderDrawColor(renderer,255,0,255,255);SDL_RenderClear(renderer);
            drawDeviceSidebar(renderer,p,sw,sh,scale,pressed,view,stick);
            drawDeviceControls(renderer,p,sw,sh,scale,pressed,view,stick);
            SDL_RenderPresent(renderer);
        };
        draw(0,{});
        const auto magenta=[](SDL_Color c) {return c.r==255 && c.g==0 && c.b==255;};
        assert(magenta(readPixel(surface,int((deviceScreenLeft(p,view)+sw/2)*scale),int(sh/2*scale))));
        assert(!magenta(readPixel(surface,2,h-3)) && !magenta(readPixel(surface,w-3,side ? 2 : h-3)));
        if(side) assert(!magenta(readPixel(surface,w-3,h-3)) && magenta(readPixel(surface,int((150+sw-1)*scale),2)));
        if(const char* directory=std::getenv("FROND_ZODIAC_SCREENSHOT_DIR")) {
            const std::string path=std::string(directory)+"/"+name+".png";
            assert(IMG_SavePNG(surface,path.c_str())==0);
        }
        for(size_t i=0;i<p.count;++i) {
            const auto& b=p.buttons[i];if(!deviceControlShown(b,view) || b.icon==DeviceControlIcon::stick)continue;
            const auto r=deviceButtonRect(p,b,sw,sh,view);
            const int cx=int((r.x+r.w*0.5f)*scale),cy=int((r.y+r.h*0.7f)*scale);
            draw(0,{});const int up=brightness(readPixel(surface,cx,cy));
            draw(deviceKeyBit(b.key),{});const int held=brightness(readPixel(surface,cx,cy));
            assert(held<up);
        }
        const auto r=deviceStickRect(p,sw,sh,view);
        const int kx=int((r.x+r.w*0.5f)*scale),ky=int((r.y+r.h*0.5f)*scale),off=int(r.w*0.42f*scale);
        draw(0,{});const int rest=brightness(readPixel(surface,kx+off,ky)),centre=brightness(readPixel(surface,kx,ky+2));
        draw(0,{1,0,true});const int pushed=brightness(readPixel(surface,kx+off,ky));
        assert(pushed>rest+20);
        draw(deviceKeyBit(keyIdStickPress),{0,0,true});assert(brightness(readPixel(surface,kx,ky+2))<centre);
        // The power LED right of the power key: only with the profile's LED, dark grey when off, then lit
        // green, red and amber.
        {
            const DeviceButton* power=nullptr;
            for(size_t i=0;i<p.count;++i) if(p.buttons[i].key==keyIdPower && deviceControlShown(p.buttons[i],view)) power=&p.buttons[i];
            assert(power);
            const auto pr=deviceButtonRect(p,*power,sw,sh,view);
            const float unitScale=float(pr.w)/power->bounds.w;
            const int lx=int((pr.x+pr.w*0.5f+28*unitScale)*scale),ly=int((pr.y+pr.h*0.5f)*scale);
            DeviceStick lamp{};
            draw(0,lamp);const SDL_Color none=readPixel(surface,lx,ly);
            lamp.lampShown=true;
            draw(0,lamp);const SDL_Color off=readPixel(surface,lx,ly);
            assert(brightness(off)<brightness(none) && off.r<60 && off.g<60);
            lamp.lamp=1;draw(0,lamp);const SDL_Color green=readPixel(surface,lx,ly);
            assert(green.g>180 && green.r<160);
            lamp.lamp=2;draw(0,lamp);const SDL_Color red=readPixel(surface,lx,ly);
            assert(red.r>200 && red.g<140);
            lamp.lamp=3;draw(0,lamp);const SDL_Color amber=readPixel(surface,lx,ly);
            assert(amber.r>200 && amber.g>130 && amber.b<120);
            if(const char* directory=std::getenv("FROND_ZODIAC_SCREENSHOT_DIR")) {
                const std::string path=std::string(directory)+"/"+name+"-led-amber.png";
                assert(IMG_SavePNG(surface,path.c_str())==0);
            }
        }
        if(const char* directory=std::getenv("FROND_ZODIAC_SCREENSHOT_DIR")) {
            draw(deviceKeyBit(keyIdHard1)|deviceKeyBit(keyIdTriggerRight),{0.7f,-0.7f,true});
            const std::string path=std::string(directory)+"/"+name+"-held.png";
            assert(IMG_SavePNG(surface,path.c_str())==0);
        }
        SDL_DestroyRenderer(renderer);SDL_FreeSurface(surface);
    }
    // A fitted renderer lays out each arrangement at its own shape.
    for(auto [view,ww,wh,rotation]:{std::tuple{around,1560,800,Rotation::portrait_0},std::tuple{below,800,1560,Rotation::portrait_0},
                                    std::tuple{around,1200,1000,Rotation::landscape_90},std::tuple{below,800,1280,Rotation::landscape_270},
                                    std::tuple{below,1080,2400,Rotation::landscape_90}}) {
        assert(deviceControlViewForWindow(p,{},ww,wh).arrangement==view.arrangement);
        auto* win=SDL_CreateWindow("Zodiac",0,0,ww,wh,SDL_WINDOW_RESIZABLE);assert(win);
        guest.frame.assign(480*320,0xffffffff);
        SdlRenderer renderer(win,&guest,1,display,rotation,false,WindowFit::fit,0x0b0c11,view);
        assert(renderer.Valid());renderer.Draw(true,deviceKeyBit(keyIdHard1),{0.5f,0,true});
        const auto layout=renderer.Layout();
        const int sw=rotation==Rotation::landscape_90 || rotation==Rotation::landscape_270 ? 320 : 480,sh=800-sw;
        const float aspect=float(deviceControlsWidth(p,sw,view))/(sh+deviceControlsHeight(p,sw,view));
        assert(std::fabs(float(layout.width)/layout.height-aspect)<0.01f && (layout.width==ww || layout.height==wh));
        SDL_DestroyWindow(win);
    }
}

// A view without the button bar art: its keys can't be pressed, the host keys still work, and the bar is back after SetView.
static void barHidden() {
    Guest guest(deviceTypeTX);auto display=guest.display();
    DeviceControlView bare;bare.bare=true;
    TouchInput input(&guest,1,display,Rotation::portrait_0,bare);
    const auto& profile=deviceControls(deviceTypeTX);
    const int width=display.width,height=display.height+display.graffitiHeight;
    const auto home=deviceButtonRect(profile,profile.buttons[0],width,height);
    const int x=home.x+10,y=home.y+10;
    key(SDLK_F1,true);input.HandleEvents();guest.expect({{keyIdHard1,true}});
    key(SDLK_F1,false);input.HandleEvents();guest.expect({{keyIdHard1,false}});
    mouse(SDL_MOUSEBUTTONDOWN,x,y);input.HandleEvents();guest.expect({});
    mouse(SDL_MOUSEBUTTONUP,x,y);input.HandleEvents();guest.expect({});assert(!input.PressedButtons());
    input.SetView(DeviceControlView{},1);
    mouse(SDL_MOUSEBUTTONDOWN,x,y);input.HandleEvents();guest.expect({{profile.buttons[0].key,true}});
    mouse(SDL_MOUSEBUTTONUP,x,y);input.HandleEvents();guest.expect({{profile.buttons[0].key,false}});
    input.SetView(bare,1);
    mouse(SDL_MOUSEBUTTONDOWN,x,y);input.HandleEvents();guest.expect({});
    mouse(SDL_MOUSEBUTTONUP,x,y);input.HandleEvents();guest.expect({});
    key(SDLK_F1,true);input.HandleEvents();guest.expect({{keyIdHard1,true}});
    key(SDLK_F1,false);input.HandleEvents();guest.expect({{keyIdHard1,false}});
}
// Psion Revo: every keyboard key and silkscreen icon is hit at its own spot at 1x and 2x, keys send
// their KSCAN matrix KeyId, and icon taps land on the digitiser where EPOC answers to that icon.
static void revoControls() {
    const auto& art=revoArt(RevoLegends::uk);
    // EPOC's own icon areas in LCD pixels, from a tap sweep of the 1.06(390) ROM: x0, x1, y0, y1. The
    // sweep started at y 0, so Menu runs to the digitiser's top edge and the bottom row to its bottom.
    struct Area {const char* name;int x0,x1,y0,y1;};
    const Area areas[]={{"icon-menu",-46,-5,-revoLcdY,33},{"icon-clipboard",-46,-5,34,69},{"icon-infrared",-46,-5,70,103},
                        {"icon-zoom-in",-46,-5,104,138},{"icon-zoom-out",-46,-5,139,159},{"icon-system",-46,19,165,202},
                        {"icon-contacts",21,78,165,202},{"icon-agenda",79,136,165,202},{"icon-email",137,194,165,202},
                        {"icon-phone",195,252,165,202},{"icon-time",253,310,165,202},{"icon-calc",311,367,165,202},
                        {"icon-jotter",368,424,165,202},{"icon-extras",425,481,165,202}};
    std::bitset<128> seen;
    int keys=0,icons=0;
    for(size_t i=0;i<art.count;++i) {
        const auto& k=art.keys[i];
        const KeyId id=revoArtKey(k);
        if(k.part==RevoPart::keyboard) {
            assert(id==revoKey(k.column,k.row) && !seen[id-keyIdKeyboard]);
            seen.set(id-keyIdKeyboard);++keys;
        } else {
            assert(id==keyInvalid);++icons;
        }
    }
    assert(keys==53 && icons==14);
    assert(revoArtKey(art.keys[revoKeyIndex(RevoLegends::uk,"esc")])==revoKey(2,6));
    for(const float scale:{1.f,2.f}) {
        const auto layout=revoDeviceLayout(true,scale);
        assert(layout.body.w==int(std::lround(revoBodyWidth*scale)) && layout.screen.w==int(480*scale) && layout.screen.h==int(160*scale));
        for(size_t i=0;i<art.count;++i) {
            const auto& k=art.keys[i];
            for(const auto r:{revoKeyRect(layout,k),revoKeyLowerRect(layout,k)}) {
                if(r.w<=0)continue;
                assert(revoKeyAt(layout,r.x+r.w/2,r.y+r.h/2)==int(i));
                assert(revoKeyAt(layout,r.x+1,r.y+1)==int(i) && revoKeyAt(layout,r.x+r.w-2,r.y+r.h-2)==int(i));
            }
            if(k.part!=RevoPart::silkscreen)continue;
            const Area* area=nullptr;
            for(const auto& a:areas) if(std::string_view(a.name)==k.name)area=&a;
            assert(area);
            const auto r=revoKeyRect(layout,k);
            // The middle and the corners of the art fall inside EPOC's area (clamped to the digitiser).
            for(const auto [x,y]:{std::pair{r.x+r.w/2,r.y+r.h/2},std::pair{r.x+1,r.y+1},std::pair{r.x+r.w-2,r.y+r.h-2}}) {
                int px,py;
                assert(revoGuestPen(layout,x,y,px,py));
                assert(px>=area->x0-1 && px<=area->x1+1 && py>=area->y0-1 && py<=std::max(area->y1+1,revoDigitiserHeight-revoLcdY));
            }
        }
        // The LCD's corners are its own pixels, and the keyboard is off the digitiser.
        int px,py;
        assert(revoGuestPen(layout,layout.screen.x,layout.screen.y,px,py) && px==0 && py==0);
        assert(revoGuestPen(layout,layout.screen.x+layout.screen.w-1,layout.screen.y+layout.screen.h-1,px,py) && px==479 && py==159);
        assert(revoKeyAt(layout,layout.screen.x+10,layout.screen.y+10)==-1);
        assert(!revoGuestPen(layout,layout.keyboard.x+layout.keyboard.w/2,layout.keyboard.y+layout.keyboard.h/2,px,py));
        // With the keyboard hidden only the lid is left.
        const auto lid=revoDeviceLayout(false,scale);
        assert(lid.keyboard.w==0 && lid.body.h==int(std::lround(revoLidHeight*scale)));
        for(size_t i=0;i<art.count;++i) assert((revoKeyRect(lid,art.keys[i]).w>0)==(art.keys[i].part==RevoPart::silkscreen));
    }
    {DeviceControlView v;v.revo=RevoVariant::revo;assert(deviceControlSize(deviceControls(deviceTypePsionRevo,v),480,160,v).y==revoLidHeight+revoKeyboardHeight);v.keyboard=false;assert(deviceControlSize(deviceControls(deviceTypePsionRevo,v),480,160,v).y==revoLidHeight);}
    // Through the event handler: a click on a key holds its matrix spot, one on an icon or the LCD moves the pen.
    Guest guest(deviceTypePsionRevo);
    DisplayConfiguration display{480,160,0,0};
    guest.setDisplay(display);
    DeviceControlView view;
    view.revo=RevoVariant::revo;
    SdlEventHandler input(&guest,1,display,Rotation::portrait_0,view);
    input.SetDirectCapture(false);
    const auto layout=revoDeviceLayout(true);
    input.SetLayout({0,0,1,1},false);
    auto click=[&](int x,int y,bool down) {
        SDL_Event e{};e.type=down ? SDL_MOUSEBUTTONDOWN : SDL_MOUSEBUTTONUP;
        e.button.button=SDL_BUTTON_LEFT;e.button.x=x;e.button.y=y;input.HandleEvent(e);
    };
    for(const char* name:{"q","esc","enter","fn","space"}) {
        const auto& k=art.keys[revoKeyIndex(RevoLegends::uk,name)];
        const auto r=revoKeyRect(layout,k);
        click(r.x+r.w/2,r.y+r.h/2,true);
        click(r.x+r.w/2,r.y+r.h/2,false);
        guest.expect({{revoArtKey(k),true},{revoArtKey(k),false}});
        guest.noPen();
    }
    for(const auto& a:areas) {
        const auto r=revoKeyRect(layout,art.keys[revoKeyIndex(RevoLegends::uk,a.name)]);
        int px,py;
        assert(revoGuestPen(layout,r.x+r.w/2,r.y+r.h/2,px,py));
        click(r.x+r.w/2,r.y+r.h/2,true);
        guest.pen(true,px,py);
        click(r.x+r.w/2,r.y+r.h/2,false);
        guest.pen(false);
        guest.expect({});
    }
    click(layout.screen.x+100,layout.screen.y+50,true);
    guest.pen(true,100,50);
    click(layout.screen.x+100,layout.screen.y+50,false);
    guest.pen(false);
    // Palm host keys don't reach the matrix: F5 (Voice) would be revoKey(6,0), n.
    for(const bool down:{true,false}) {
        SDL_Event e{};e.type=down ? SDL_KEYDOWN : SDL_KEYUP;
        e.key.keysym.sym=SDLK_F5;e.key.keysym.scancode=SDL_SCANCODE_F5;input.HandleEvent(e);
    }
    guest.expect({});
    // The Revo doesn't turn: a rotation leaves the pen where it was.
    input.SetRotation(Rotation::landscape_90);
    click(layout.screen.x+100,layout.screen.y+50,true);
    guest.pen(true,100,50);
    click(layout.screen.x+100,layout.screen.y+50,false);
    guest.pen(false);
    // Replays on the Revo take power and numbered keys, not the other Palm key names.
    {
        const char* path="build/revo-keys.replay";
        InputReplay replay;
        std::string error;
        { std::ofstream f(path); f << "0 key-down power\n1 key-up power\n2 key-down " << int(revoKey(4,4)) << "\n"; }
        assert(replay.Load(path,&guest,480,160,error));
        { std::ofstream f(path); f << "0 key-down voice\n"; }
        assert(!replay.Load(path,&guest,480,160,error));
        assert(replay.Load(path,480,160,error));
        std::remove(path);
    }
    // The host keyboard reaches the same matrix spots.
    for(const auto [scan,name]:{std::pair{SDL_SCANCODE_A,"a"},std::pair{SDL_SCANCODE_ESCAPE,"esc"},std::pair{SDL_SCANCODE_RETURN,"enter"},
                                std::pair{SDL_SCANCODE_LSHIFT,"lshift"},std::pair{SDL_SCANCODE_UP,"up"}}) {
        const int index=revoKeyIndex(RevoLegends::uk,name);
        if(index<0){std::fprintf(stderr,"no Revo key %s\n",name);assert(false);}
        assert(revoHostKey(scan)==revoArtKey(art.keys[index]));
    }
}
static void zaurusSwivelPanel() {
    Guest guest(deviceTypeSpitz);
    DisplayConfiguration display{480, 640, 0, 192};
    guest.setDisplay(display);
    constexpr uint32_t colours[] = {0xff0000ff, 0xff00ff00, 0xffff0000, 0xff00ffff};
    guest.frame.resize(display.width * display.height);
    for (unsigned y = 0; y < display.height; ++y) {
        for (unsigned x = 0; x < display.width; ++x) {
            const unsigned quadrant = (x >= display.width / 2) + 2 * (y >= display.height / 2);
            guest.frame[y * display.width + x] = colours[quadrant];
        }
    }
    DeviceControlView view;
    view.zaurus = ZaurusStyle::view;
    for (const auto [ww, wh, fit] : {std::tuple{1500, 900, WindowFit::fit}, std::tuple{800, 1000, WindowFit::fit},
                                     std::tuple{1500, 900, WindowFit::fill}}) {
        SDL_Window* window = SDL_CreateWindow("Zaurus Folded", 0, 0, ww, wh, 0);
        assert(window);
        for (const auto rotation : {Rotation::portrait_0, Rotation::landscape_90,
                                    Rotation::portrait_180, Rotation::landscape_270}) {
            SdlRenderer renderer(window, &guest, 1, display, rotation, false, fit, 0, view);
            assert(renderer.Valid());
            renderer.Draw(true);
            const auto layout = renderer.Layout();
            const bool turned = int(rotation) % 2;
            const auto lcd = zaurusDeviceLayout(turned ? display.height : display.width,
                                                turned ? display.width : display.height, *view.zaurus).screen;
            auto* output = SDL_GetRenderer(window);
            // A fitted window draws the device on its own texture: read the window it was copied to.
            SDL_SetRenderTarget(output, nullptr);
            SDL_RenderSetScale(output, 1, 1);
            SDL_RenderSetViewport(output, nullptr);
            auto* shot = SDL_CreateRGBSurfaceWithFormat(0, ww, wh, 32, SDL_PIXELFORMAT_RGBA32);
            assert(shot);
            assert(SDL_RenderReadPixels(output, nullptr, shot->format->format, shot->pixels, shot->pitch) == 0);
            SdlEventHandler input(&guest, 1, display, rotation, view);
            input.SetDirectCapture(false);
            input.SetLayout(layout, true);
            for (const int px : {8, lcd.w - 9}) for (const int py : {8, lcd.h - 9}) {
                const int x = layout.x + int((lcd.x + px + 0.5f) * layout.scaleX);
                const int y = layout.y + int((lcd.y + py + 0.5f) * layout.scaleY);
                const int dx = int((x + 0.5f - layout.x) / layout.scaleX) - lcd.x;
                const int dy = int((y + 0.5f - layout.y) / layout.scaleY) - lcd.y;
                const int rawX = rotation == Rotation::landscape_90 ? lcd.h - 1 - dy :
                                 rotation == Rotation::landscape_270 ? dy :
                                 rotation == Rotation::portrait_180 ? lcd.w - 1 - dx : dx;
                const int rawY = rotation == Rotation::landscape_90 ? dx :
                                 rotation == Rotation::landscape_270 ? lcd.w - 1 - dx :
                                 rotation == Rotation::portrait_180 ? lcd.h - 1 - dy : dy;
                const uint32_t colour = guest.frame[rawY * display.width + rawX];
                const auto pixel = readPixel(shot, x, y);
                assert(pixel.r == (colour & 255) && pixel.g == ((colour >> 8) & 255) && pixel.b == ((colour >> 16) & 255));
                SDL_Event event{};
                event.type = SDL_MOUSEBUTTONDOWN;
                event.button.button = SDL_BUTTON_LEFT;
                event.button.x = x;
                event.button.y = y;
                input.HandleEvent(event);
                guest.pen(true, rawX, rawY);
                event.type = SDL_MOUSEBUTTONUP;
                input.HandleEvent(event);
                guest.pen(false);
            }
            // The first draw repaints the controls: they and the off lamps land in the fitted window.
            const auto device = zaurusDeviceLayout(turned ? display.height : display.width,
                                                   turned ? display.width : display.height, *view.zaurus);
            const auto& body = device.side;
            auto windowPixel = [&](float dx, float dy) {
                return readPixel(shot, layout.x + int((dx + 0.5f) * layout.scaleX), layout.y + int((dy + 0.5f) * layout.scaleY));
            };
            const auto lamp = windowPixel(body.x + 27, body.y + body.h - 11);
            assert(std::abs(lamp.r - 75) < 12 && std::abs(lamp.g - 78) < 12 && std::abs(lamp.b - 82) < 12);
            const auto art = windowPixel(body.x + body.w / 2.f, body.y + body.h / 2.f);
            assert(art.r + art.g + art.b > 30);
            SDL_FreeSurface(shot);
        }
        SDL_DestroyWindow(window);
    }
}

static void zaurusSwivelRepaint() {
    constexpr uint64_t ms = 1'000'000;
    constexpr ZaurusViewState portrait{true, true}, foldedLandscape{true, false};
    constexpr unsigned width = 480, height = 640;
    constexpr uint32_t white = 0xffffffff, green = 0xff18c38c, black = 0xff000000;
    std::vector<uint32_t> clamshell(width * height, white), folded(width * height, white);
    for (unsigned row = 0; row < 36; ++row) {
        std::fill_n(clamshell.begin() + row * width, 36, row < 20 ? green : black);
        std::fill_n(folded.begin() + (height - 36 + row) * width, 36, row < 20 ? green : black);
    }

    ZaurusSwivel quick(false, width, height);
    assert(!quick.Update(0, clamshell.data(), true));
    quick.Observe(true, 0);
    assert(quick.HoldFrame());
    std::fill_n(clamshell.begin() + 48 * width, width * 500, black);
    assert(!quick.Update(100 * ms, clamshell.data(), true));  // An app redraw never sets the angle.
    assert(!quick.Update(200 * ms, folded.data(), true));
    folded[100 * width] = black;
    assert(!quick.Update(400 * ms, folded.data(), true));
    assert(!quick.Update(1049 * ms, nullptr, true));
    assert(quick.Update(1050 * ms, nullptr, true) == portrait && !quick.HoldFrame());

    ZaurusSwivel slow(false, width, height);
    assert(!slow.Update(0, clamshell.data(), true));
    slow.Observe(true, 0);
    assert(slow.Update(5000 * ms, nullptr, true) == foldedLandscape && slow.HoldFrame());
    assert(!slow.Update(6500 * ms, folded.data(), true) && slow.HoldFrame());
    assert(slow.Update(7150 * ms, nullptr, true) == portrait && !slow.HoldFrame());

    ZaurusSwivel delayed(false, width, height);
    assert(!delayed.Update(0, clamshell.data(), true));
    delayed.Observe(true, 0);
    assert(delayed.Update(5000 * ms, nullptr, true) == foldedLandscape);
    assert(!delayed.Update(35000 * ms, clamshell.data(), true) && !delayed.Portrait());
    assert(!delayed.Update(40000 * ms, folded.data(), true));
    assert(delayed.Update(40650 * ms, nullptr, true) == portrait);

    auto overlapping = folded;
    for (unsigned row = 0; row < 36; ++row)
        std::copy_n(clamshell.begin() + row * width, 36, overlapping.begin() + row * width);
    ZaurusSwivel mixed(false, width, height);
    assert(!mixed.Update(0, clamshell.data(), true));
    mixed.Observe(true, 0);
    assert(mixed.Update(5000 * ms, nullptr, true) == foldedLandscape);
    assert(!mixed.Update(12000 * ms, overlapping.data(), true) && mixed.HoldFrame());
    assert(!mixed.Update(13000 * ms, folded.data(), true) && mixed.HoldFrame());
    assert(mixed.Update(13650 * ms, nullptr, true) == portrait);

    ZaurusSwivel reverse(false, width, height);
    assert(!reverse.Update(0, clamshell.data(), true));
    reverse.Observe(true, 0);
    reverse.Observe(false, 100 * ms);
    assert(!reverse.Update(150 * ms, clamshell.data(), true) && !reverse.HoldFrame());

    ZaurusSwivel off(false, width, height);
    assert(!off.Update(0, clamshell.data(), true));
    off.Observe(true, 0);
    assert(off.Update(10 * ms, nullptr, false) == foldedLandscape);
    assert(!off.Update(80000 * ms, nullptr, false));
    assert(!off.Update(81000 * ms, folded.data(), true) && off.HoldFrame());
    assert(off.Update(81650 * ms, nullptr, true) == portrait && !off.HoldFrame());

    ZaurusSwivel alternate(false, width, height);
    alternate.Observe(true, 0);
    assert(alternate.Update(5000 * ms, nullptr, true) == foldedLandscape);
    assert(alternate.Update(12000 * ms, nullptr, true) == portrait);

    ZaurusSwivel restored(true, width, height);
    assert(restored.Update(0, clamshell.data(), true) == foldedLandscape);
    assert(!restored.Update(100 * ms, folded.data(), true));
    assert(restored.Update(750 * ms, nullptr, true) == portrait);
}
int main(int argc,char** argv) {
    SDL_setenv("SDL_VIDEODRIVER","dummy",1);assert(SDL_Init(SDL_INIT_VIDEO|SDL_INIT_EVENTS)==0);
    if(argc==2 && std::strcmp(argv[1],"--tg50-visibility")==0) {
        tg50Visibility();SDL_Quit();puts("PASS: TG50 independent keyboard/jog visibility, app row, mouse/touch releases, rotations and fitted/fractional layouts");return 0;
    }
    if(argc==2 && std::strcmp(argv[1],"--tg50-live-display")==0) {
        tg50LiveDisplay();SDL_Quit();puts("PASS: TG50 display command parsing and live view/fit changes with releases and hit areas");return 0;
    }
    if(argc==2 && std::strcmp(argv[1],"--zodiac")==0) {
        zodiacControls();SDL_Quit();puts("PASS: Zodiac below and around arrangements, keys, Bluetooth, stick, game controller, multi-touch, releases and pressed art");return 0;
    }
    if(argc==2 && std::strcmp(argv[1],"--clie-gamepad")==0) {
        clieGamepad();SDL_Quit();puts("PASS: TG50 game controller below and around, keys, hit areas, jog tab placements and pressed art");return 0;
    }
    if(argc==2 && std::strcmp(argv[1],"--tg50-layout")==0) {
        tg50RuntimeTab();SDL_Quit();puts("PASS: TG50 sidebar/LCD pixel boundaries and pen bounds at fractional scales and four rotations");return 0;
    }
    zaurusSwivelPanel();
    zaurusSwivelRepaint();
    barHidden();
    firmwarePowerInput();
    const auto& profile=deviceControls(deviceTypeTX);
    assert(profile.count==9 && profile.style==DeviceControlStyle::tx && profile.height==84);
    // TX: the five-way nearly fills the bar's height, its select key a rounded rectangle; each app
    // key stands clear of it.
    assert(profile.navigator.y==5 && profile.navigator.h==74 && profile.navigator.w==104);
    assert(profile.select.w==58 && profile.select.h==28 && profile.selectCorner>0 && profile.selectCorner<profile.select.h*0.5f);
    assert(profile.buttons[1].bounds.x+profile.buttons[1].bounds.w<profile.navigator.x &&
           profile.buttons[2].bounds.x>profile.navigator.x+profile.navigator.w);
    const auto& e2=deviceControls(deviceTypeE2);
    assert(e2.count==9 && e2.height==96 && e2.style==DeviceControlStyle::e2);
    // E2: a 118x90 five-way in a 96-unit bar and 44x36 app keys.
    assert(e2.navigator.w==118 && e2.navigator.h==90 && e2.navigator.y+e2.navigator.h<e2.height);
    assert(e2.select.w==60 && e2.select.h==34 && e2.selectCorner>0);
    for(int k=0;k<4;++k)assert(e2.buttons[k].bounds.w==44 && e2.buttons[k].bounds.h==36);
    // E2 app keys follow the ROM: hard1-4 are Calendar, Contacts, Tasks and Note Pad, left to right.
    for(int k=0;k<4;++k)assert(e2.buttons[k].key==KeyId(keyIdHard1+k) && (k==0 || e2.buttons[k].bounds.x>e2.buttons[k-1].bounds.x));
    assert(e2.buttons[1].bounds.x+e2.buttons[1].bounds.w<e2.navigator.x && e2.buttons[2].bounds.x>e2.navigator.x+e2.navigator.w);
    assert(deviceControls(deviceTypePV).height==0);
    assert(&deviceControls(deviceTypeFrankenE2)==&e2);
    for (size_t i=0;i<deviceControls(deviceTypeFrankenE2).count;++i)
        assert(deviceControls(deviceTypeFrankenE2).buttons[i].key!=keyIdPower);
    assert(!deviceSilkscreen(deviceTypeFrankenE2).count && !deviceSilkscreen(deviceTypeFrankenE2).height);
    // A different device may use an app key for Calendar and separate up/down buttons.
    const DeviceButton otherButtons[]={{keyIdHard1,{4,4,30,30},"Calendar",DeviceControlIcon::calendar},
                                      {keyIdUp,{40,4,30,30},"Up",DeviceControlIcon::up}};
    const DeviceControlProfile other{160,40,otherButtons,2,{0,0,0,0},0,{0,0,0,0}};
    assert(deviceControlAt(other,160,200,50,215)==keyIdUp);
    exercise(deviceTypeTX);
    exercise(deviceTypeE2);
    exercise(deviceTypeFrankenE2);
    exercise(deviceTypeZire72);
    zireAndM515();
    silkscreen(deviceTypeE2);
    silkscreen(deviceTypeZire72);
    lcdScaling();
    tg50RuntimeTab();
    tg50LiveDisplay();
    zodiacControls();
    clieGamepad();
    zodiacRightStick();
    revoControls();
    SDL_Quit();puts("PASS: TX, E2 and Zire 72 device buttons, holds/chords, focus/drag/rotation release, touch isolation, scales, pressed rendering and E2 and Zire 72 silkscreens; Zire 72, m515, IIIx, m125 and TG50 hit areas, the Palm III, IIIe, IIIxe, IIIc, V, Vx, m100, m105, m130, m500, c500, m505 and m520 art, pressed art and silkscreens; TG50 keyboard and side tab hiding; Zodiac arrangements, stick and keys; iPAQ 210, rx1950 and h4350 bars and h4350 keyboard hiding; T415 art, jog tab and silkscreen; TG50 game controller art; Revo keys, icons, pen and host keys");
}
