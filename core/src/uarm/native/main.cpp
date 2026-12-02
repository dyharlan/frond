#include <stdexcept>
#pragma GCC diagnostic ignored "-Wmultichar"

#include <SDL.h>
#include <SDL_image.h>
#include <pthread.h>
#include <csignal>
#include <unistd.h>

#include <charconv>
#include <cstring>
#include <iomanip>
#include <iostream>
#include <memory>
#include <mutex>
#include <optional>
#include <sstream>
#include <string>
#include <thread>
#include <vector>
#include <fstream>
#include <iterator>

#include "Cli.h"
#include "Commands.h"
#include "DesktopControl.h"
#include "WindowId.h"
#include "CardSwap.h"
#include "CardTool.h"
#include "storage/ZaurusCf.h"
#include "FileUtil.h"
#include "FrondPerformance.h"
#include "HostSerial.h"
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-parameter"
#include "SerialModem.h"
#include "SerialPrinter.h"
#pragma GCC diagnostic pop
#include "HostInfrared.h"
#include "UsbHostBridge.h"
#include "../../common/sync/SyncManager.h"
#include "Logging.h"
#include "MainLoop.h"
#include "InputReplay.h"
#include "RenderThread.h"
#include "Rotation.h"
#include "ZodiacSpeed.h"
#define TSF_IMPLEMENTATION
#include "ZodiacMusicSynth.h"
#include "ZodiacMidiOut.h"
#ifndef __ANDROID__
#include "ZodiacRtMidi.h"
#else
// In the app (ZodiacMidiJni.cpp): the MIDI output the app's MidiManager side sends from.
std::unique_ptr<ZodiacMidiOut::Port> zodiacAndroidMidiPort();
#endif

#ifdef __ANDROID__
// In the app (android_main.cpp): the guest OS turned its screen, in SysGetOrientation's numbers. Guest thread.
void frondGuestOrientationChanged(int orientation);
// In the app: the guest's alarm LED or vibrate motor changed. Guest thread.
void frondGuestAttentionChanged(int ledColour, bool vibrate, bool lamp);
#endif
#include "SdlAudioDriver.h"
#include "SdlMicrophone.h"
#include "SdlEventHandler.h"
#include "DeviceControls.h"
#include "DisplayChange.h"
#include "SdlRenderer.h"
#include "WindowLayout.h"
#include "ZaurusSwivel.h"
#include "WindowScale.h"
#include "argparse.h"
#include "audio_queue.h"
#include "buffer.h"
#include "cputil.h"
#include "device.h"
#include "deviceSonyTG50.h"
#include "device_configuration.h"
#include "device_type5.h"
#include "md5.h"
#include "rom_info5.h"
#include "sdcard.h"
#include "session/session_file5.h"
#include "soc_PXA.h"
#include "soc_pv.h"
#include "soc_IMX1.h"
#include "soc_PalmZ22.h"
#include "soc_S3C2442.h"
#include "soc_Revo.h"
#include "rx1950_nand_image.h"
#include "spitz_nand.h"
#include "spitz_font_rom.h"
#include "CPU.h"
#include "MachineSession.h"
#include "MsProCards.h"
#include "MemoryStickImage.h"

#include <filesystem>

using namespace std;

struct Options {
    string norOrSession;
    optional<string> nand;
    optional<string> sd;
    optional<unsigned int> gdbPort;
    optional<unsigned int> mips; // MHz of the core clock; unset follows the device's own clock (Original).
    optional<string> speed;      // --speed: original, a Faster multiplier (2x) or uncapped
    bool disableAudio;
    unsigned int audioPeriod;
    optional<string> script;
    optional<unsigned int> ramSize;
    bool smallWindow;
    optional<float> windowScale;
    bool smoothLcd;
    bool hideKeyboard;
    // The button bar art and its keys start left out (a host using a controller).
    bool hideButtons;
    // The CLIÉ game controller at start (the machine setting); unset keeps the session's.
    optional<bool> gamepad;
    bool hideJogControls;
    optional<JogPlacement> jogPlacement;
    // Where the jog controls go in landscape with the game controller; unset is beside.
    optional<JogLandscape> jogLandscape;
    WindowFit windowFit;
    // --window-hidden: the desktop embeds the window and maps it, or asks for window-show.
    bool windowHidden;
    uint32_t windowBackground;
    optional<DisplayMode> displayMode;
    optional<string> device;
    bool experimentalFastAudio;
    bool lowLatencyQueue;
    optional<unsigned int> runFor;
    optional<string> framebufferOutput;
    optional<string> inputReplay;
    bool emulatedTime;  // --emulated-time
    optional<string> desktopSocket;
    bool testPalmWifi;
    optional<string> saveOnDisconnect;
    optional<string> workFolder;
    optional<string> serial;
    optional<string> infrared;
    optional<string> usb;
    bool zaurusUsbProbe, zaurusUsbStorageProbe, zaurusUsbNetworkProbe;
    optional<vector<string>> zaurusUsbWriteCheck;
    optional<unsigned> zaurusPcLinkFiles;
    bool syncNetwork{false};
    optional<string> syncFolder, syncProfile, syncMachine, syncUser;  // --sync-*
    optional<string> bluetooth;
    bool musicHooks{false};  // --music-hooks
    std::optional<std::string> musicSoundFont;  // --music-soundfont
    std::optional<std::string> musicMidiOut;    // --music-midi-out
    bool cardSwap;                  // the frontend changed the card files while the machine was off
    optional<string> cardIdentity;  // the card put in: 64 hex digits
    bool cardProtected;
    optional<string> sd2CardIdentity;
    bool sd2CardProtected;
    optional<string> engine;
    optional<string> psionModel;  // --psion-model: revo-plus or mako
    optional<string> spitzProm;
    optional<string> microdrive;
    bool microdriveWritable;
    optional<string> compactFlash;
    bool compactFlashProtected;
    bool spitzMmc;
    bool spitzFactoryReset;
    bool viewFollowsWindow;  // --view-turn window
    bool disableRumble;      // --no-rumble
    bool directStick;        // --direct-stick
    optional<string> controllerMap;  // --controller-map
    bool headphonesIn;       // --headphones-in
    BatteryPower battery{};  // --battery
    bool anyFirmware;        // --any-firmware: any rx1950 CEBL; recorded in the session
};

namespace {
// The art for a Revo: the Revo Plus shows the Mako's legends while EPOC runs with the US locale.
RevoVariant revoVariant(DeviceType5 device, const SocRevo& soc) {
    if (device == deviceTypePsionRevo618c) return RevoVariant::psion618c;
    if (device != deviceTypePsionRevoPlus) return RevoVariant::revo;
    return soc.Locale() == 2 ? RevoVariant::mako : RevoVariant::revoPlus;
}


    // The session has a Memory Stick Pro, opened into the SD card store by applySession.
    bool msProCard = false;
    // Under --card-swap, a slot that holds another card than the one saved, the same card changed
    // elsewhere, or none. It resumes ejected and the card it holds now goes in once the guest has
    // run swapInsertDelay awake, as a hot swap would. The stick's write protection is set from
    // `msProtect`.
    bool sdSwapped = false, sd2Swapped = false, msSwapped = false, msProtect = false;
    bool sdInsertOnSwap = true;
    // The session's second SD card (the Zodiac's slot 2) was saved in its slot.
    bool secondCardIn = false;
    bool cfIn = false, cfSwapped = false;
    // A v9 session's NAND, attached from nand.frondnand once the SoC is made. A NAND in RAM came
    // from malloc (a session) or new[] (--nand or a blank one), freed that way once a save moves
    // it onto a file.
    std::optional<frondMachine::Media> nandMedia;
    bool nandFromMalloc = false;
    // The session was made with --any-firmware (its metadata says so).
    bool sessionAnyFirmware = false;
    // The host's time when the session was saved, in Unix seconds, if its metadata has it.
    std::optional<int64_t> sessionSavedAt;
    // Guest time awake between the eject and the insert, so the card driver handles the removal
    // first, and for an SD card until SoC::SdRemovalHandled says it has where the board can tell. A
    // guest the eject doesn't wake, or that never handles it, gets the card after swapInsertLimit.
    constexpr uint64_t swapInsertDelay = 500000000, swapInsertLimit = 5000000000;  // ns
    constexpr size_t AUDIO_QUEUE_SIZE = 44100 / MAIN_LOOP_FPS * 10;

    uint32_t ramSizeFromMemorySize(uint32_t memorySize) {
        return memorySize ? (1u << (31 - __builtin_clz(memorySize))) : 0;
    }

    int windowWidth(DisplayConfiguration& displayConfiguration, Rotation rotation) {
        switch (rotation) {
            case Rotation::landscape_90:
            case Rotation::landscape_270:
                return displayConfiguration.height + displayConfiguration.graffitiHeight;

            default:
                return displayConfiguration.width;
        }
    }

    int windowHeight(DisplayConfiguration& displayConfiguration, Rotation rotation) {
        switch (rotation) {
            case Rotation::landscape_90:
            case Rotation::landscape_270:
                return displayConfiguration.width;

            default:
                return displayConfiguration.height + displayConfiguration.graffitiHeight;
        }
    }

    SDL_Window* initSdl(const char* title, DisplayConfiguration& displayConfiguration, float& scale, Rotation rotation,
                        const DeviceControlProfile& controls, const DeviceControlView& controlView, bool resizable,
                        bool hidden) {
        // The window is often not the focused one (embedded in the desktop app, or beside it), and SDL
        // drops controller events then; SdlEventHandler decides when they count.
        SDL_SetHint(SDL_HINT_JOYSTICK_ALLOW_BACKGROUND_EVENTS, "1");
#ifdef _WIN32
        // A child of the desktop's window has to work in the same pixels as it.
        if (hidden) SDL_SetHint(SDL_HINT_WINDOWS_DPI_AWARENESS, "permonitorv2");
#endif
        if (SDL_Init(SDL_INIT_VIDEO | SDL_INIT_EVENTS | SDL_INIT_AUDIO) < 0) {
            cerr << "could not initialize SDL: " << SDL_GetError() << endl;
            return nullptr;
        }
        // Game controllers are for the desktop, and it runs without them if SDL can't start them.
        // On Android the app maps them to keys itself.
#ifndef __ANDROID__
        if (SDL_InitSubSystem(SDL_INIT_GAMECONTROLLER) < 0) cerr << "no game controllers: " << SDL_GetError() << endl;
#endif

        IMG_Init(IMG_INIT_PNG);

        atexit(SDL_Quit);

        const auto size = deviceControlSize(controls, windowWidth(displayConfiguration, rotation),
                                            windowHeight(displayConfiguration, rotation), controlView);
        SDL_Rect usable{};
        if (scale == 0) {
            scale = SDL_GetDisplayUsableBounds(0, &usable) == 0
                ? fittingWindowScale(size.x, size.y, usable.w, usable.h)
                : 1.f;
        }
        auto window = SDL_CreateWindow(title, SDL_WINDOWPOS_UNDEFINED, SDL_WINDOWPOS_UNDEFINED,
                                       scale * size.x, scale * size.y,
                                       SDL_WINDOW_ALLOW_HIGHDPI | (resizable ? SDL_WINDOW_RESIZABLE : 0) |
                                       (hidden ? SDL_WINDOW_HIDDEN : 0));

        return window;
    }

    void sdlResizeWindow(SDL_Window* window, DisplayConfiguration& displayConfiguration, float scale,
                         Rotation rotation, const DeviceControlProfile& controls, const DeviceControlView& controlView) {
        const auto size = deviceControlSize(controls, windowWidth(displayConfiguration, rotation),
                                            windowHeight(displayConfiguration, rotation), controlView);
        SDL_SetWindowSize(window, scale * size.x, scale * size.y);
    }

    void copy(Buffer& buffer, size_t size, const void* data) {
        if (size == 0 || data == nullptr) {
            buffer.data = nullptr;
            buffer.size = 0;

            return;
        }

        buffer.data = malloc(size);
        buffer.size = size;

        memcpy(buffer.data, data, size);
    }

    bool z22Image(const uint8_t* data, size_t size) {
        return data && palmZ22NandImage5(size, [&](size_t at, uint8_t* bytes, size_t count) {
            memcpy(bytes, data + at, count);
            return true;
        });
    }

    bool z22Image(NAND* chip) {
        const size_t pageBytes = nandPageBytes(chip);
        if (pageBytes != S3cNand::pageSize) return false;
        return palmZ22NandImage5(nandRawBytes(chip), [&](size_t at, uint8_t* bytes, size_t count) {
            uint8_t page[S3cNand::pageSize];
            const auto offset = at % pageBytes;
            if (count > pageBytes - offset || !nandReadRawPage(chip, at / pageBytes, page)) return false;
            memcpy(bytes, page + offset, count);
            return true;
        });
    }

    DeviceType5 zaurusNandDevice(NAND* chip) {
        const size_t size = nandRawBytes(chip);
        const size_t pageBytes = nandPageBytes(chip);
        const size_t prefix = spitzNandBootPrefixSize(size);
        if (!prefix || !pageBytes) return deviceTypeInvalid;
        vector<uint8_t> bytes((prefix + pageBytes - 1) / pageBytes * pageBytes);
        for (size_t i = 0; i < bytes.size(); i += pageBytes)
            if (!nandReadRawPage(chip, i / pageBytes, bytes.data() + i)) return deviceTypeInvalid;
        SpitzNandInfo info;
        return spitzReadNandInfoFromPrefix(bytes.data(), prefix, size, info)
            ? spitzNandDevice(info.model) : deviceTypeInvalid;
    }

    bool applySession(const frondSession::Contents& contents, const std::filesystem::path& folder,
                      Buffer& nor, Buffer& nand, Buffer& ram, Buffer& savestate, uint32_t& ramSize,
                      RomInfo5& romInfo, optional<DisplayMode>& displayMode, DeviceType5 requestedDevice,
                      DeviceType5& sessionDevice, bool& embeddedCard, const Options& options) {
        const auto* profile = deviceProfileNamed5(contents.deviceName.c_str());
        if (!profile || profile->deviceType == deviceTypeInvalid) {
            cerr << "this session is for " << contents.deviceName << ", which Frond can't run" << endl;
            return false;
        }
        if (deviceProfileRuns68k5(profile->deviceType)) {
            cerr << "this session is for " << contents.deviceName << ", which runs in frond-68k" << endl;
            return false;
        }
        sessionDevice = profile->deviceType;
        if (requestedDevice != deviceTypeInvalid && sessionDevice != requestedDevice) {
            cerr << "--device " << deviceName5(requestedDevice) << " doesn't match the session's device "
                 << profile->name << endl;
            return false;
        }
        if (options.nand) {
            cerr << "separate NAND image cannot be used with session file" << endl;
            return false;
        }
        const auto records = frondNative::parseSessionMetadata(contents.metadata);
        sessionAnyFirmware = records.anyFirmware;
        sessionSavedAt = records.savedAt;
        if (!records.microdrive.empty() && deviceTypeIsZaurus5(sessionDevice)) {
            if (!deviceTypeHasZaurusMicrodrive5(sessionDevice)) return false;
            if (!frondNative::validMicrodriveToken(records.microdrive)) return false;
            frondNative::microdriveGeneration() = records.microdrive;
        }
        ramSize = contents.ramSize;
        if (ramSize == 0) ramSize = ramSizeFromMemorySize(contents.memory.size());
        displayMode = static_cast<DisplayMode>(contents.displayMode);
        copy(nor, contents.nor.size(), contents.nor.data());
        copy(nand, contents.nand.size(), contents.nand.data());
        nandFromMalloc = true;
        for (const auto& media : contents.media) {
            if (media.kind != frondMachine::kindNand) continue;
            if (nandMedia || nand.data) {
                cerr << "session NAND is described twice" << endl;
                return false;
            }
            nandMedia = media;
            nand.size = media.physicalSize;
        }
        copy(ram, contents.memory.size(), contents.memory.data());
        copy(savestate, contents.savestate.size(), contents.savestate.data());
        bool hasSd = false;
        for (const auto& media : contents.media)
            if (media.kind == frondMachine::kindSd) hasSd = true;
        if (hasSd) {
            if (profile->sdMax == 0) {
                cerr << "session SD card is not supported by device profile" << endl;
                return false;
            }
            if (options.sd) {
                cerr << "session already contains an SD card" << endl;
                return false;
            }
            for (const auto& media : contents.media)
                if (media.kind == frondMachine::kindSd &&
                    !deviceProfileSdSizeValid5(profile->deviceType, media.physicalSize)) {
                    cerr << "session SD card is not supported by device profile" << endl;
                    return false;
                }
            if (!frondNative::attachFolderMedia(contents, folder, frondMachine::kindSd)) {
                cerr << "session SD sidecar is missing or unreadable" << endl;
                return false;
            }
            embeddedCard = true;
        }
        // A classic stick's size must be one the device takes.
        for (const auto& media : contents.media) {
            if (media.kind != frondMachine::kindMs) continue;
            if (media.logicalSize & 0xfffff || !deviceProfileMsSizeValid5(profile->deviceType, media.logicalSize >> 20)) {
                cerr << "session Memory Stick is not supported by device profile" << endl;
                return false;
            }
        }
        // A Memory Stick Pro opens into the SD card store; the controller takes it after the SoC is made.
        for (const auto& media : contents.media) {
            if (media.kind != frondMachine::kindMsPro) continue;
            if (hasSd || !deviceProfileMsProSizeValid5(profile->deviceType, media.physicalSize >> 20)) {
                cerr << "session Memory Stick Pro is not supported by device profile" << endl;
                return false;
            }
            if (!frondNative::attachFolderMedia(contents, folder, frondMachine::kindMsPro)) {
                cerr << "session Memory Stick Pro sidecar is missing or unreadable" << endl;
                return false;
            }
            embeddedCard = true;
            msProCard = true;
        }
        // The Zodiac's second SD slot opens into its own card store, and goes in before the state loads.
        for (const auto& media : contents.media) {
            if (media.kind != frondMachine::kindSd2) continue;
            if (profile->board != DeviceBoard5::imx1Zodiac || !deviceProfileSdSizeValid5(profile->deviceType, media.physicalSize)) {
                cerr << "session second SD card is not supported by device profile" << endl;
                return false;
            }
            if (!frondNative::attachFolderMedia(contents, folder, frondMachine::kindSd2)) {
                cerr << "session second SD sidecar is missing or unreadable" << endl;
                return false;
            }
            secondCardIn = media.inserted;
            frondNative::slotCards().sd2Protected = media.writeProtected;
        }
        for (const auto& media : contents.media) {
            if (media.kind != frondMachine::kindCf) continue;
            if (!deviceTypeIsZaurus5(profile->deviceType) || options.compactFlash ||
                !frondNative::attachFolderMedia(contents, folder, frondMachine::kindCf)) {
                cerr << "session CF card is unsupported, missing or unreadable" << endl;
                return false;
            }
            cfIn = media.inserted;
            frondNative::slotCards().cfProtected = media.writeProtected;
        }
        cfSwapped = contents.cfSwapped;
        if (cfSwapped && std::filesystem::exists(folder / frondMachine::cfSibling))
            frondNative::noteTakenOut(frondMachine::cfSibling, true);
        // What the slots carry outside the card store, kept to the next save.
        for (const auto& media : contents.media) {
            if (media.kind == frondMachine::kindSd) {
                frondNative::slotCards().sdProtected = media.writeProtected;
                sdInsertOnSwap = media.inserted;
            }
            if (media.kind == frondMachine::kindMs) frondNative::msOpened(media.identity, media.contentGeneration);
            if (media.kind == frondMachine::kindMs || media.kind == frondMachine::kindMsPro) msProtect = media.writeProtected;
        }
        sdSwapped = contents.sdSwapped;
        sd2Swapped = contents.sd2Swapped;
        msSwapped = contents.msSwapped;
        if (profile->detect == DeviceDetect5::epocRom) {
            if (!deviceProfileTakesEpocRom5(sessionDevice, deviceProfileEpocRom5(static_cast<const uint8_t*>(nor.data), nor.size))) {
                cerr << "session device profile does not match ROM" << endl;
                return false;
            }
            return true;
        }
        if (profile->detect == DeviceDetect5::nandBoot) {
            if (nor.size || ram.size || !savestate.size) {
                cerr << "Palm Z22 session requires NAND and complete machine state" << endl;
                return false;
            }
            return true;
        }
        romInfo = RomInfo5(nor.data, nor.size);
        if (!deviceTypeIsZaurus5(sessionDevice) && profile->detect != DeviceDetect5::norSize &&
            !deviceProfileTakesArmRom5(sessionDevice, romInfo.GetDeviceType())) {
            cerr << "session device profile does not match ROM" << endl;
            return false;
        }
        return true;
    }

    bool readSession(const Options& options, Buffer& nor, Buffer& nand, Buffer& ram,
                     Buffer& savestate, uint32_t& ramSize, RomInfo5& romInfo,
                     optional<DisplayMode>& displayMode, DeviceType5& requestedDevice,
                     DeviceType5& sessionDevice, bool& embeddedCard, std::string& sessionFolder) {
        const std::filesystem::path path(options.norOrSession);
        frondSession::Contents contents;
        std::filesystem::path folder;
        const std::filesystem::path work = options.workFolder ? *options.workFolder : std::string();
        frondSession::CardSwap swap;
        const auto readCardIdentity = [](const optional<string>& text, bool protect, const char* flag,
                                         frondSession::CardSwapSlot& slot) {
            if (text && !frondNative::parseIdentityHex(*text, slot.identity)) {
                cerr << flag << " takes the card's identity as 64 hex digits" << endl;
                return false;
            }
            slot.identityGiven = text.has_value();
            slot.writeProtected = protect;
            return true;
        };
        if (!readCardIdentity(options.cardIdentity, options.cardProtected, "--card-identity", swap.first) ||
            !readCardIdentity(options.sd2CardIdentity, options.sd2CardProtected, "--sd2-card-identity", swap.second))
            return false;
        if (frondSession::loadPath(path, contents, folder, frondSession::msPhysicalBytes, work,
                                   options.cardSwap ? &swap : nullptr)) {
            sessionFolder = folder.string();
            return applySession(contents, folder, nor, nand, ram, savestate, ramSize, romInfo,
                                displayMode, requestedDevice, sessionDevice, embeddedCard, options);
        }

        // A folder that didn't load is not read as a file. When it holds a card file, that is the
        // likely cause: a card the session doesn't describe.
        std::error_code folderEc;
        if (std::filesystem::is_directory(path, folderEc)) {
            bool cardFile = false;
            for (const auto& entry : std::filesystem::directory_iterator(path, folderEc)) {
                const auto extension = entry.path().extension().string();
                if (extension == ".frondsd" || extension == ".frondms" || extension == ".frondmsp") cardFile = true;
            }
            cerr << "session folder " << path.string() << " did not load"
                 << (cardFile ? "; a card file in it must be one the session has" : "") << endl;
            return false;
        }

        size_t norOrSessionLen{0};
        unique_ptr<uint8_t[]> norOrSessionData;
        if (!util::ReadFile(options.norOrSession, norOrSessionData, norOrSessionLen)) return false;

        if (SessionFile5::IsSessionFile(norOrSessionLen, norOrSessionData.get())) {
            const auto* bytes = norOrSessionData.get();
            const uint32_t version =
                uint32_t(bytes[4]) | (uint32_t(bytes[5]) << 8) | (uint32_t(bytes[6]) << 16) |
                (uint32_t(bytes[7]) << 24);
            if (version < SessionFile5::kVersionV6) {
                SessionFile5 sessionFile;
                sessionFile.Deserialize(norOrSessionLen, bytes);
                return false;
            }
            cerr << "invalid session image" << endl;
            return false;
        }
        SpitzNandInfo zaurusInfo;
        const auto zaurusDevice = spitzReadNandInfo(norOrSessionData.get(), norOrSessionLen, zaurusInfo)
            ? spitzNandDevice(zaurusInfo.model) : deviceTypeInvalid;
        const bool z22 = z22Image(norOrSessionData.get(), norOrSessionLen);
        if (z22 || requestedDevice == deviceTypePalmZ22) {
            if (z22 && requestedDevice != deviceTypeInvalid && requestedDevice != deviceTypePalmZ22) {
                cerr << "selected device profile does not match Palm Z22 NAND" << endl;
                return false;
            }
            if (!z22) {
                cerr << "expected a raw Palm Z22 NAND image with spare bytes and valid boot headers" << endl;
                return false;
            }
            if (options.nand) {
                cerr << "give the Palm Z22 NAND image as the main input file" << endl;
                return false;
            }
            requestedDevice = deviceTypePalmZ22;
            nand = {norOrSessionLen, norOrSessionData.release()};
            return true;
        } else if (deviceTypeIsZaurus5(requestedDevice) || deviceTypeIsZaurus5(zaurusDevice)) {
            if (requestedDevice == deviceTypeInvalid) requestedDevice = zaurusDevice;
            if ((zaurusDevice != deviceTypeInvalid && requestedDevice != zaurusDevice) ||
                (requestedDevice != deviceTypeSpitz && zaurusDevice == deviceTypeInvalid)) {
                cerr << "Zaurus NAND does not match the selected device" << endl;
                return false;
            }
            if (options.nand) {
                cerr << "Give the Zaurus NAND backup as the main input file" << endl;
                return false;
            }
            const auto& profile = *deviceProfile5(requestedDevice);
            vector<uint8_t> flash;
            const bool rawNand = norOrSessionLen == profile.nandSize;
            if (!rawNand && (!spitzImportDbk(norOrSessionData.get(), norOrSessionLen, flash) ||
                             flash.size() != profile.nandSize)) {
                cerr << profile.displayName << " needs a Sharp DBK backup or raw NAND image with spare bytes" << endl;
                return false;
            }

            unique_ptr<uint8_t[]> prom;
            size_t promSize = profile.norSize;
            if (options.spitzProm) {
                if (!util::ReadFile(*options.spitzProm, prom, promSize)) return false;
                if (promSize != profile.norSize || memcmp(prom.get(), "\xff\xff\xff\xff", 4) == 0) {
                    cerr << "Expected an 8 MiB Zaurus CS0 boot PROM" << endl;
                    return false;
                }
            } else {
                prom = make_unique<uint8_t[]>(promSize);
                memset(prom.get(), 0xff, promSize);
                if (requestedDevice != deviceTypeSpitz &&
                    !frondZaurusFontRom::fillFallback(prom.get(), promSize)) {
                    cerr << "Could not prepare the Zaurus CS0 font resources" << endl;
                    return false;
                }
            }
            if (requestedDevice != deviceTypeSpitz || !options.spitzProm) {
                vector<uint8_t> kernel;
                const auto* data = rawNand ? norOrSessionData.get() : flash.data();
                if (!spitzExtractKernel(data, profile.nandSize, kernel)) {
                    cerr << "The NAND image does not contain a stock Sharp zImage" << endl;
                    return false;
                }
            }
            nor = {promSize, prom.release()};
            if (rawNand) nand = {norOrSessionLen, norOrSessionData.release()};
            else {
                nand = {flash.size(), new uint8_t[flash.size()]};
                memcpy(nand.data, flash.data(), flash.size());
            }
            return true;
        } else if (const auto epoc = deviceProfileEpocRom5(norOrSessionData.get(), norOrSessionLen);
                   deviceTypeIsPsionRevo5(requestedDevice) ||
                   (requestedDevice == deviceTypeInvalid && epoc != DeviceEpocRom5::none)) {
            // A Psion Revo family ROM image, told by its EPOC header: 8 MiB for the Revo and Revo Plus, 16 MiB
            // for the 618c. None of them has NAND.
            if (requestedDevice == deviceTypeInvalid) requestedDevice = deviceProfileEpocDevice5(epoc);
            if (!deviceProfileTakesEpocRom5(requestedDevice, epoc)) {
                cerr << (epoc == DeviceEpocRom5::revo618c ? "This is a Psion Revo 618c ROM image (16 MiB); choose the Psion Revo 618c"
                         : epoc == DeviceEpocRom5::revo   ? "This is a Psion Revo ROM image (8 MiB); choose the Psion Revo or Revo Plus"
                                                          : "Expected a Psion Revo ROM image (EPOC Release 5)")
                     << endl;
                return false;
            }
            if (options.nand) {
                cerr << "The Psion Revo has no NAND" << endl;
                return false;
            }
            ramSize = 0;
            nor = {norOrSessionLen, norOrSessionData.release()};
            nand = {0, nullptr};
            ram.size = savestate.size = 0;
            ram.data = savestate.data = nullptr;
            return true;
        } else {
            romInfo = RomInfo5(norOrSessionData.get(), norOrSessionLen);
            // Devices without a card header are only started by name.
            if (!romInfo.IsValid() && (requestedDevice == deviceTypeInvalid ||
                                       deviceProfile5(requestedDevice)->detect != DeviceDetect5::norSize)) {
                cerr << "provided file is neither a supported ROM nor a session image" << endl;
                return false;
            }

            size_t nandLen{0};
            unique_ptr<uint8_t[]> nandData;

            if (options.nand) {
                if (!util::ReadFile(options.nand, nandData, nandLen)) return false;
                if (z22Image(nandData.get(), nandLen)) {
                    cerr << "this NAND is for Palm Z22; give it as the main input file" << endl;
                    return false;
                }
            } else {
                nandLen = deviceConfigurationGetNandSize(romInfo.GetDeviceType());
                nandData = nandLen > 0 ? make_unique<uint8_t[]>(nandLen) : nullptr;
                memset(nandData.get(), 0xff, nandLen);
            }

            ramSize = 0;

            nor.size = norOrSessionLen;
            nor.data = norOrSessionData.release();

            nand.size = nandLen;
            nand.data = nandData.release();

            ram.size = savestate.size = 0;
            ram.data = savestate.data = nullptr;
        }

        return true;
    }

    bool run(const Options& requested) {
        frondNative::managedMicrodriveFolder().clear();
        frondNative::microdriveGeneration().clear();
        cfIn = cfSwapped = false;
        sdInsertOnSwap = true;
        frondNative::slotCards().cfProtected = false;
        Options options = requested;
        if (!options.cardSwap && (options.cardIdentity || options.cardProtected)) {
            cerr << "--card-identity and --card-protected go with --card-swap" << endl;
            return false;
        }
        if (!options.cardSwap && (options.sd2CardIdentity || options.sd2CardProtected)) {
            cerr << "--sd2-card-identity and --sd2-card-protected go with --card-swap" << endl;
            return false;
        }
        if (options.sd2CardProtected && !options.sd2CardIdentity) {
            cerr << "--sd2-card-protected requires --sd2-card-identity" << endl;
            return false;
        }
        if (options.gdbPort && (*options.gdbPort == 0 || *options.gdbPort > 65535)) {
            cerr << "GDB port must be 1..65535" << endl;
            return false;
        }

        if (options.framebufferOutput && !options.runFor) {
            cerr << "--framebuffer-output requires --run-for" << endl;
            return false;
        }
        if (options.runFor && (options.script || *options.runFor == 0)) {
            cerr << "--run-for requires a positive duration and cannot be combined with --script" << endl;
            return false;
        }
        if (options.desktopSocket && (options.runFor || options.script)) {
            cerr << "--desktop-socket cannot be combined with --run-for or --script" << endl;
            return false;
        }
        if (options.testPalmWifi && (!options.desktopSocket || options.saveOnDisconnect)) {
            cerr << "--test-palm-wifi needs --desktop-socket and disables session saves" << endl;
            return false;
        }
        if (options.saveOnDisconnect && (!options.desktopSocket || !frondPosix::IsAbsolutePath(*options.saveOnDisconnect))) {
            cerr << "--save-on-disconnect takes an absolute path and needs --desktop-socket" << endl;
            return false;
        }
        if (options.saveOnDisconnect) {
            string error;
            if (!LockSessionForCore(*options.saveOnDisconnect, error)) {
                cerr << error << endl;
                return false;
            }
        }
        HostSerial::Config serialConfig;
        // modem: the core's Hayes modem on the serial port, on devices with capabilities.modem.
        const bool serialModem = options.serial && *options.serial == "modem";
        // printer: Frond Printer on the serial port, on boards whose port gives guest time (HostUartPort::ModemSide).
        const bool serialPrinter = options.serial && *options.serial == "printer";
        if (options.serial && !serialModem && !serialPrinter && !HostSerial::Parse(*options.serial, serialConfig)) {
            cerr << "--serial must be off, pty, tcp:PORT (PORT 0..65535), unix:PATH, sync, modem or printer" << endl;
            return false;
        }
        HostSerial::Config infraredConfig;
        const bool infraredPhone = options.infrared && *options.infrared == "phone";
        const bool infraredPrinter = options.infrared && *options.infrared == "printer";
        const bool infraredSync = options.infrared && *options.infrared == "sync";
        if (options.infrared && !infraredPhone && !infraredPrinter && !infraredSync && !HostSerial::Parse(*options.infrared,infraredConfig)) {
            cerr << "--irda must be off, pty, tcp:PORT, unix:PATH, phone, printer or sync" << endl; return false;
        }
        const unsigned zaurusUsbProbe = options.zaurusUsbProbe + options.zaurusUsbStorageProbe +
                                        options.zaurusUsbNetworkProbe + options.zaurusUsbWriteCheck.has_value() +
                                        options.zaurusPcLinkFiles.has_value();
        if (options.zaurusPcLinkFiles && (!*options.zaurusPcLinkFiles || *options.zaurusPcLinkFiles > UINT16_MAX)) {
            cerr << "--zaurus-pc-link-files needs a TCP port from 1 to 65535" << endl;
            return false;
        }
        if (zaurusUsbProbe > 1 || (zaurusUsbProbe && options.usb)) {
            cerr << "Choose only one USB connection or Zaurus USB probe" << endl;
            return false;
        }
        optional<UsbBusHost::StorageWriteCheck> storageWriteCheck;
        if (options.zaurusUsbWriteCheck) {
            const auto& args = *options.zaurusUsbWriteCheck;
            UsbBusHost::StorageWriteCheck check{};
            const auto& lba = args[0];
            const auto parsed = std::from_chars(lba.data(), lba.data() + lba.size(), check.lba);
            const auto readSector = [](const string& path, auto& sector) {
                std::ifstream input(path, std::ios::binary);
                return input.read(reinterpret_cast<char*>(sector.data()), sector.size()) &&
                       input.peek() == std::char_traits<char>::eof();
            };
            if (parsed.ec != std::errc{} || parsed.ptr != lba.data() + lba.size() || !check.lba ||
                !readSector(args[1], check.expected) || !readSector(args[2], check.replacement) ||
                check.expected == check.replacement) {
                cerr << "The Zaurus Drive write check needs a nonzero decimal LBA and two different 512-byte files." << endl;
                return false;
            }
            storageWriteCheck = std::move(check);
        }
        HostSerial::Config usbConfig;
        // on: the cable in with no endpoint, for a device whose USB is a network link (the rx1950's RNDIS).
        const bool usbCable = options.usb && *options.usb == "on";
        if (options.usb && !usbCable && !HostSerial::Parse(*options.usb, usbConfig)) {
            cerr << "--usb must be off, on, pty, tcp:PORT (PORT 0..65535), unix:PATH or sync" << endl;
            return false;
        }
        {
            frondSync::SyncOptions sync;
            sync.network = options.syncNetwork;
            sync.root = options.syncFolder.value_or("");
            sync.profile = options.syncProfile.value_or("");
            sync.machineKey = options.syncMachine.value_or("");
            sync.userName = options.syncUser.value_or("");
            sync.network = sync.network || frondSync::ConfiguredHotSyncUsesNetwork(sync);
            frondSync::SyncManager::Get().Configure(sync);
            frondSync::SyncManager::Get().SetListener([](const std::string& line) { cout << "sync: " << line << endl; });
        }
        if (options.audioPeriod < 64 || options.audioPeriod > 8192) {
            cerr << "--audio-period must be 64..8192 frames" << endl;
            return false;
        }
        if (options.mips && *options.mips == 0) {
            cerr << "MHz must be finite" << endl;
            return false;
        }
        SpeedSetting5 speed;
        if (options.speed && !SpeedSetting5::Parse(*options.speed, speed)) {
            cerr << "--speed must be " << SpeedSetting5::Choices() << endl;
            return false;
        }
        if (options.speed && options.mips) {
            cerr << "--speed and --mips can't be used together" << endl;
            return false;
        }

        DeviceType5 requestedDevice = deviceTypeInvalid;
        if (options.device) {
            const auto* profile = deviceProfileNamed5(options.device->c_str());
            if (!profile) {
                cerr << "unknown device profile " << *options.device << endl;
                return false;
            }
            if (profile->deviceType == deviceTypeInvalid) {
                cerr << profile->name << " isn't supported yet" << endl;
                return false;
            }
            requestedDevice = profile->deviceType;
        }

        Buffer nor{}, nand{}, memory{}, savestate{};
        RomInfo5 romInfo;
        optional<DisplayMode> displayMode = nullopt;
        uint32_t ramSize{0};

        bool embeddedCard = false;
        DeviceType5 sessionDevice = DeviceType5::deviceTypeInvalid;
        string sessionFolder;
        if (!readSession(options, nor, nand, memory, savestate, ramSize, romInfo, displayMode,
                         requestedDevice, sessionDevice, embeddedCard, sessionFolder))
            return false;
        const string sessionPath = sessionFolder.empty() ? string() : string(options.norOrSession);
        const DeviceType5 deviceType = sessionDevice != DeviceType5::deviceTypeInvalid
            ? sessionDevice : requestedDevice != deviceTypeInvalid ? requestedDevice
                                                                   : romInfo.GetDeviceType();
        const bool spitz = deviceTypeIsZaurus5(deviceType);
        const bool hasMicrodrive = deviceTypeHasZaurusMicrodrive5(deviceType);
        const bool z22 = deviceType == deviceTypePalmZ22;
        const bool revo = deviceTypeIsPsionRevo5(deviceType);
        const bool fastByDefault = spitz || revo || deviceType == deviceTypeZire31 || z22;
        const bool fastEngine = options.engine.value_or(fastByDefault ? "fast" : "exact") == "fast";
        if ((!spitz && (options.spitzProm || options.microdrive || options.compactFlash)) ||
            (options.compactFlashProtected && !options.compactFlash) ||
            (options.compactFlash && cfSwapped) ||
            (options.spitzMmc && (!spitz || !options.sd || sessionDevice != deviceTypeInvalid)) ||
            (options.spitzFactoryReset && (!spitz || deviceType == deviceTypeSpitz || sessionDevice != deviceTypeInvalid)) ||
            (options.microdrive && !hasMicrodrive) ||
            (options.microdriveWritable && !options.microdrive) ||
            (options.spitzProm && sessionDevice != deviceTypeInvalid)) {
            cerr << "Zaurus boot and storage options require the matching device and input files" << endl;
            return false;
        }
        if (!spitz && romInfo.IsValid() && deviceProfile5(romInfo.GetDeviceType()) &&
            !deviceProfileTakesArmRom5(deviceType, romInfo.GetDeviceType())) {
            cerr << "selected device profile does not match ROM" << endl;
            return false;
        }
        if (!spitz && romInfo.IsValid() && romInfo.GetDeviceType() == deviceTypeInvalid &&
            (romInfo.GetCompanyId() == 0x736f6e79 /* sony */ || !deviceProfile5(deviceType) ||
             deviceProfile5(deviceType)->detect != DeviceDetect5::norSize)) {
            cerr << romInfo << "unknown ROM device identity" << endl;
            return false;
        }
        const bool isTx = deviceType == DeviceType5::deviceTypeTX;
        // Devices told by NOR size alone have no card header for RomInfo5.
        const bool sizeDetected = deviceProfile5(deviceType) && deviceProfile5(deviceType)->detect == DeviceDetect5::norSize;
        const bool rx1950 = deviceProfile5(deviceType) && deviceProfile5(deviceType)->board == DeviceBoard5::s3c2442Rx1950;
        // The desktop passes saved serial settings; unsupported devices skip them.
        if (options.desktopSocket && !(deviceProfile5(deviceType) && deviceProfile5(deviceType)->capabilities.serial))
            serialConfig = HostSerial::Config{};
        if (options.experimentalFastAudio) {
            const auto digest=md5(static_cast<uint8_t*>(nor.data),nor.size);
            const auto* audioProfile = deviceProfile5(deviceType);
            const bool qualified = audioProfile && deviceProfileFastAudioQualified5(
                *audioProfile,digest.c_str(),romInfo.GetFirmwareVariant());
            if (!qualified) {
                cerr << "low-latency audio requires a qualified device NOR image" << endl;
                return false;
            }
        }
        if (isTx) {
            cerr << "EXPERIMENTAL Palm TX: reset and session testing" << endl;
            if (nor.size != deviceProfile5(deviceType)->norSize ||
                (sessionDevice == DeviceType5::deviceTypeInvalid && !options.nand)) {
                cerr << "TX requires a 16 MiB NOR image and an explicit --nand image" << endl;
                return false;
            }
        } else if (revo) {
            cerr << "device: " << deviceName5(deviceType) << " (Psion Revo ROM, " << nor.size << " bytes)" << endl;
        } else if (z22) {
            cerr << "device: palm-z22 (raw NAND, " << nand.size << " bytes)" << endl;
        } else if (!rx1950 && !spitz) {
            romInfo.Print(cerr, deviceType);
        }

        if (!spitz && !revo && !z22 && !sizeDetected && (!romInfo.IsValid() || deviceType == DeviceType5::deviceTypeInvalid))
            return false;

        // A new rx1950 takes HP's CEBL.nbf as its NOR and an OS .nbf (HP's CEOS.nbf, or one that lays out the same) as --nand, made into the 64 MB flash here.
        if (rx1950 && sessionDevice == deviceTypeInvalid) {
            if (options.anyFirmware) {
                if (nor.size != 0xa5a + 256 * 1024) {
                    cerr << "HP iPAQ rx1950: the NOR must be a CEBL.nbf (0xa5a byte header, 256 KiB eboot)" << endl;
                    return false;
                }
            } else if (!rx1950IsCebl(static_cast<const uint8_t*>(nor.data), nor.size)) {
                cerr << "HP iPAQ rx1950: the NOR must be HP's CEBL.nbf from the WM5 ROM 1.01.00 ENG" << endl;
                return false;
            }
            if (!options.nand) {
                cerr << "HP iPAQ rx1950: --nand must be the OS image (CEOS.nbf)" << endl;
                return false;
            }
            vector<uint8_t> flash;
            string why;
            if (!rx1950NandImage(static_cast<const uint8_t*>(nor.data) + 0xa5a, 256 * 1024,
                                 static_cast<const uint8_t*>(nand.data), nand.size, flash, why)) {
                cerr << "HP iPAQ rx1950: the OS image (--nand) isn't a usable .nbf: " << why << endl;
                return false;
            }
            if (!options.anyFirmware && !rx1950IsCeos(static_cast<const uint8_t*>(nand.data), nand.size))
                cerr << "HP iPAQ rx1950: this OS image isn't HP's tested CEOS.nbf" << endl;
            delete[] static_cast<uint8_t*>(nand.data);
            nand.data = new uint8_t[flash.size()];
            nand.size = flash.size();
            memcpy(nand.data, flash.data(), flash.size());
        }

        if (options.ramSize) {
            if (ramSize == 0) {
                if (*options.ramSize == 0) {
                    cerr << "unsupported RAM size: zero MiB" << endl;
                    return false;
                }
                if (*options.ramSize > (UINT32_MAX >> 20)) {
                    cerr << "unsupported RAM size: MiB value overflows" << endl;
                    return false;
                }
                ramSize = *options.ramSize << 20;
            } else {
                cerr << "cannot specify RAM size for an existing session" << endl;
                return false;
            }
        }

        if (ramSize == 0) ramSize = isTx ? (32ul << 20) : romInfo.GetRecommendedRamSize();
        // The ROM header doesn't distinguish the Zodiac models or report their RAM sizes.
        if (!options.ramSize && sessionDevice == deviceTypeInvalid &&
            (deviceProfile5(deviceType)->board == DeviceBoard5::imx1Zodiac || rx1950 || spitz || revo || z22))
            ramSize = deviceProfile5(deviceType)->minRam;

        if (!deviceConfigurationSupportsRamSize(deviceType, ramSize)) {
            cerr << "unsupported RAM size: " << ramSize << " bytes" << endl;
            return false;
        }

        cerr << "using RAM size: " << ramSize << " bytes" << endl << endl;

        if (!displayMode.has_value())
            displayMode = options.displayMode.value_or(
                deviceConfigurationDefaultDisplayMode(deviceType));

        if (!deviceConfigurationDeviceSupportsDisplayMode(deviceType, *displayMode)) {
            cerr << "unsupported display mode for device" << endl;
            return false;
        }

        auto firmwareError = deviceProfileValidateFirmware5(deviceType, nor.size, nand.size,
            sessionDevice != deviceTypeInvalid, options.nand.has_value() || spitz || z22, romInfo.GetFirmwareVariant());
        if (firmwareError == DeviceFirmwareError5::none && romInfo.IsValid())
            firmwareError = deviceProfileValidateNorLayout5(deviceType, romInfo.GetHeaderOffset(),
                                                            sessionDevice != deviceTypeInvalid,
                                                            romInfo.HasSmallAndBigCards());
        if (firmwareError != DeviceFirmwareError5::none) {
            cerr << "invalid firmware geometry for device profile";
            if (firmwareError == DeviceFirmwareError5::norSize && deviceProfile5(deviceType)->norSize)
                cerr << ": invalid NOR size; expected " << deviceProfile5(deviceType)->norSize << " bytes";
            if (firmwareError == DeviceFirmwareError5::norLayout) {
                if (deviceProfile5(deviceType)->norLayout == DeviceNorLayout5::smallAndBigCards)
                    cerr << ": invalid NOR layout; expected a small card at 0x0 and a big card at 0x20000";
                else
                    cerr << ": invalid NOR layout; expected the card header at 0x" << hex
                         << e2NorHeaderOffset5 << dec;
            }
            if (firmwareError == DeviceFirmwareError5::nandSize)
                cerr << ": invalid NAND size; expected " << deviceConfigurationGetNandSize(deviceType) << " bytes";
            cerr << endl;
            return false;
        }

        // The rx1950 and Revo run here but aren't runner devices (frond-run, recipes and count-check are Palm OS only).
        if (!deviceProfileRunnerEligible5(deviceType) && !rx1950 && !spitz && !revo) {
            cerr << deviceName5(deviceType) << ": native board is not implemented" << endl;
            return false;
        }

        // A ROM start has a machine folder only through --work-folder. Candidate cards a stopped
        // process left there are removed before anything else runs.
        if (sessionFolder.empty() && options.workFolder) {
            std::error_code ec;
            if (std::filesystem::is_directory(*options.workFolder, ec)) sessionFolder = *options.workFolder;
        }
        if (!sessionFolder.empty()) frondSdCandidate::cleanup(sessionFolder);

        if (options.sd) {
            const auto loaded = frondNative::loadSdImage(sessionFolder, deviceType, *options.sd);
            if (!loaded.ok) {
                if (loaded.code == "size") cout << "sd card image has bad size" << endl;
                else cerr << loaded.message << endl;
                return false;
            }
        }

        if (options.compactFlash) {
            const auto loaded = frondNative::loadSdImage(sessionFolder, deviceType, *options.compactFlash, {}, 1, true);
            if (!loaded.ok) {
                cerr << "CF: " << loaded.message << endl;
                return false;
            }
            frondNative::slotCards().cfProtected = options.compactFlashProtected;
        }
        const int gdbPort = options.gdbPort ? static_cast<int>(*options.gdbPort) : -1;

        if (options.desktopSocket && !spitz && !deviceProfileSupportsDesktop5(deviceType)) {
            cerr << deviceProfile5(deviceType)->displayName << " doesn't run in the desktop app yet" << endl;
            return false;
        }
        DisplayConfiguration displayConfiguration =
            deviceConfigurationDisplayConfigForDevice(deviceType, *displayMode);

        InputReplay replay;
        string replayError;
        // The Revo's pen also reaches the panel around its LCD.
        if (options.inputReplay &&
            !(revo ? replay.Load(*options.inputReplay, SocRevo::penRight + 1, SocRevo::penBottom + 1, replayError,
                                 SocRevo::penLeft, SocRevo::penTop, true)
                   : replay.Load(*options.inputReplay, displayConfiguration.width,
                                 displayConfiguration.height + displayConfiguration.graffitiHeight, replayError))) {
            cerr << replayError << endl;
            return false;
        }
        if (options.runFor && !replay.Finished() &&
            replay.LastEventMs() >= uint64_t(*options.runFor) * 1000) {
            cerr << "input replay extends beyond --run-for duration" << endl;
            return false;
        }

        const auto board = deviceProfile5(deviceType)->board;
        const bool pxa270 = board == DeviceBoard5::pxa270Tx || board == DeviceBoard5::pxa270Zire72 || spitz;
        if (sessionDevice == deviceTypeTG50 &&
            (memory.size != tg50RamBackingSize + 2 * MEMORY_BUFFER_GRANULARITY || !savestate.size)) {
            cerr << "TG50 session requires complete RAM and CPU/peripheral state" << endl;
            return false;
        }
        SoC* soc = nullptr;
        if (board == DeviceBoard5::imx1Zodiac) {
            // The Zodiac's machine has its own options and no GDB stub, fast audio or replay yet.
            if (options.gdbPort || options.experimentalFastAudio || options.lowLatencyQueue) {
                cerr << "--gdb and the low-latency audio options are not available on the Zodiac" << endl;
                return false;
            }
            // Its machine has an engine of its own, set below; the JIT isn't used.
            cpuSetFastEngine(false);
            string why;
            soc = SocIMX1::Create(static_cast<const uint8_t*>(nor.data), nor.size, why, deviceType);
            if (!soc) {
                cerr << deviceProfile5(deviceType)->displayName << ": " << why << endl;
                return false;
            }
#ifdef FROND_ZODIAC_DEVELOPER
            // The developer build's way in while a cold boot takes this long: a bring-up state file to
            // start a ROM run from.
            if (const char* path = getenv("FROND_ZODIAC_STATE"); path && *path && !savestate.size) {
                ifstream file(path, ios::binary);
                vector<char> bytes((istreambuf_iterator<char>(file)), istreambuf_iterator<char>());
                if (!file || bytes.empty() ||
                    !static_cast<SocIMX1*>(soc)->LoadBringUpState(reinterpret_cast<const uint8_t*>(bytes.data()), bytes.size())) {
                    cerr << "FROND_ZODIAC_STATE: " << path << " could not be loaded" << endl;
                    return false;
                }
            }
#endif
            if (fastEngine && !static_cast<SocIMX1*>(soc)->SetFastEngine(true))
                cerr << deviceProfile5(deviceType)->displayName << ": the Fast engine is not available here, running Exact" << endl;
            if (options.directStick) static_cast<SocIMX1*>(soc)->SetDirectStick(true);
            // With a SoundFont or a MIDI out taking the events, the hooks don't print them.
            if (options.musicHooks || options.musicSoundFont || options.musicMidiOut)
                static_cast<SocIMX1*>(soc)->SetMusicHooks(true, !options.musicSoundFont && !options.musicMidiOut);
        } else if (board == DeviceBoard5::s3c2442Rx1950) {
            // Low-latency audio is --low-latency-queue only: the --fast-audio preview is for Palm OS firmware.
            if (options.gdbPort || options.experimentalFastAudio) {
                cerr << "--gdb and --fast-audio are not available on the rx1950" << endl;
                return false;
            }
            // Its machine sets the engine itself, below.
            cpuSetFastEngine(false);
            string why;
            soc = SocS3C2442::Create(static_cast<const uint8_t*>(nor.data), nor.size,
                                     static_cast<uint8_t*>(nand.data), nand.size, why, options.battery,
                                     sessionDevice == deviceTypeInvalid ? options.anyFirmware : sessionAnyFirmware);
            if (!soc) {
                cerr << "HP iPAQ rx1950: " << why << endl;
                return false;
            }
            static_cast<SocS3C2442*>(soc)->SetInputGuestTime(options.emulatedTime);
            if (fastEngine && !static_cast<SocS3C2442*>(soc)->SetFastEngine(true))
                cerr << "HP iPAQ rx1950: the Fast engine is not available here, running Exact" << endl;
        } else if (board == DeviceBoard5::s3c2410Z22) {
            if (options.gdbPort || options.lowLatencyQueue) {
                cerr << "--gdb and --low-latency-queue are not available on the Palm Z22" << endl;
                return false;
            }
            cpuSetFastEngine(false);
            string why;
            auto* palm = SocPalmZ22::Create(static_cast<uint8_t*>(nand.data), nand.size, why);
            if (!palm) {
                cerr << "Palm Z22: " << why << endl;
                return false;
            }
            soc = palm;
            palm->UseGuestInputTime(options.emulatedTime);
            if (fastEngine && !palm->SetFastEngine(true))
                cerr << "Palm Z22: the Fast engine is not available here, running Exact" << endl;
        } else if (board == DeviceBoard5::windermereRevo) {
            if (options.gdbPort || options.experimentalFastAudio || options.lowLatencyQueue) {
                cerr << "--gdb and the low-latency audio options are not available on the Psion Revo" << endl;
                return false;
            }
            // Its machine sets the engine itself.
            cpuSetFastEngine(false);
            // A new machine's RTC is the host's local time, in seconds from 2000-01-01, as EPOC's default
            // locale adds no offset; 2000-01-01 00:00 where runs must repeat. The machine keeps it through
            // EPOC's cold start (WindermereOptions::keepClockOnColdStart).
            const bool repeatable = options.emulatedTime || options.runFor || options.script;
            int64_t now = 0;
            if (!repeatable) {
                const time_t host = std::time(nullptr);
                tm local{};
                if (localtime_r(&host, &local))
                    now = revoBoard::secondsFrom2000(local.tm_year + 1900, local.tm_mon + 1, local.tm_mday,
                                                     local.tm_hour, local.tm_min, local.tm_sec);
            }
            string why;
            soc = SocRevo::Create(static_cast<const uint8_t*>(nor.data), nor.size, deviceType,
                                  now <= 0 || now > int64_t(UINT32_MAX) ? 0 : uint32_t(now), fastEngine, why);
            if (!soc) {
                cerr << "Psion Revo: " << why << endl;
                return false;
            }
            if (fastEngine && !static_cast<SocRevo*>(soc)->FastEngine())
                cerr << "Psion Revo: the Fast engine is not available here, running Exact" << endl;
            // On emulated time each Run ends on guest time only, so replayed input lands at the same guest times.
            static_cast<SocRevo*>(soc)->SetHostTimeLimit(!options.emulatedTime);
        } else {
            if (!cpuSetFastEngine(fastEngine)) cerr << "the Fast engine isn't built in here, running Exact" << endl;
            soc = (board == DeviceBoard5::paravirtual)
                ? static_cast<SoC*>(new SocPV(ramSize, nor.data, nor.size, *displayMode, gdbPort))
                : static_cast<SoC*>(new SocPXA(deviceType, ramSize, nor.data, nor.size,
                                               reinterpret_cast<uint8_t*>(nand.data), nand.size,
                                               gdbPort, pxa270 ? 2 : deviceGetSocRev(),
                                               sessionDevice != deviceTypeInvalid, options.spitzFactoryReset));
        }

        if (board != DeviceBoard5::imx1Zodiac && (options.musicHooks || options.musicSoundFont || options.musicMidiOut))
            cerr << "--music-hooks, --music-soundfont and --music-midi-out are for the Tapwave Zodiac only; ignored" << endl;

        // Before the load, which applies it again over the session's saved inputs.
        if (soc->BatterySupported()) soc->SetBattery(options.battery);
        else if (options.battery != BatteryPower{}) cerr << "this device's battery can't be set yet, it stays full" << endl;
        if (options.headphonesIn && soc->HeadphonesSupported()) soc->SetHeadphones(true);
        // A Zodiac starts in its cradle, where it normally syncs; the cradle option takes it out.
        if (soc->CradleSupported()) soc->SetCradle(true);

        if (auto* chip = soc->GetNand()) {
            if (nandFromMalloc)
                nandSetDataRelease(chip, [](void* p) { free(p); });
            else
                nandSetDataRelease(chip, [](void* p) { delete[] static_cast<uint8_t*>(p); });
            if (nandMedia && !frondNand::attachFile(chip, sessionFolder, *nandMedia)) {
                cerr << "session NAND file is missing or unreadable" << endl;
                return false;
            }
            if (sessionDevice != deviceTypeInvalid && nandRawBytes(chip) == palmZ22NandBytes5 &&
                z22Image(chip) != z22) {
                cerr << "session NAND does not match its device profile" << endl;
                return false;
            }
            if (sessionDevice != deviceTypeInvalid && spitz && deviceType != deviceTypeSpitz) {
                const auto nandDevice = zaurusNandDevice(chip);
                if (nandDevice != deviceTypeInvalid && nandDevice != deviceType) {
                    cerr << "session NAND does not match its Zaurus device profile" << endl;
                    return false;
                }
            }
        } else if (nandMedia) {
            cerr << "session NAND is not supported by device profile" << endl;
            return false;
        }

        if (memory.data && memory.size > soc->GetMemoryData().size) {
            cerr << "RAM size mismatch" << endl;
            return false;
        }
        if ((sessionDevice == deviceTypeTX || deviceTypeIsZaurus5(sessionDevice)) &&
            (memory.size != soc->GetMemoryData().size || !savestate.size)) {
            cerr << (sessionDevice == deviceTypeTX ? "TX" : "Spitz")
                 << " session requires complete RAM and CPU/peripheral state" << endl;
            return false;
        }
        // The Revo's DRAM, C: with it, is only in the saved state: without one the next save would replace
        // C: with a fresh ROM boot's.
        if (deviceTypeIsPsionRevo5(sessionDevice) && !savestate.size) {
            cerr << "Psion Revo session has no saved machine state" << endl;
            return false;
        }

        if (memory.data) {
            memcpy(soc->GetMemoryData().data, memory.data, memory.size);
            free(memory.data);
        }

        auto* socPxa = dynamic_cast<SocPXA*>(soc);
        if (hasMicrodrive) {
            const std::filesystem::path folder(sessionFolder);
            const auto ownDisk = folder / frondMachine::microdriveSibling;
            std::filesystem::path disk;
            std::error_code ec;
            bool writable = options.microdriveWritable;
            if (options.microdrive) disk = *options.microdrive;
            else if (!folder.empty() && std::filesystem::is_regular_file(ownDisk, ec)) {
                disk = ownDisk;
                writable = true;
            }
            string identity;
            const bool managed = !disk.empty() && !folder.empty() && std::filesystem::equivalent(disk, ownDisk, ec);
            std::filesystem::path previous;
            if (managed && sessionDevice == deviceTypeInvalid && frondMachine::sessionFile(folder, previous)) {
                cerr << "Reopen the saved Zaurus session to use its Microdrive" << endl;
                return false;
            }
            if (managed && !frondNative::microdriveIdFor(folder, identity)) {
                cerr << "Could not read or establish the Zaurus Microdrive identity" << endl;
                return false;
            }
            if (!disk.empty() && !socPxa->MountMicrodrive(disk.string().c_str(), writable,
                                                         managed ? identity.c_str() : nullptr)) {
                cerr << "Could not open the Zaurus Microdrive image" << endl;
                return false;
            }
            if (managed) frondNative::managedMicrodriveFolder() = folder;
        }
        if (options.spitzMmc && !socPxa->SetSpitzMmcCard(true)) return false;
        auto* memoryStick = socPxa ? socPxa->GetMemoryStick() : nullptr;
        if (msProCard) {
            if (!frondNative::attachMsPro(memoryStick, false) ||
                (msSwapped && !msCtrlrProtect(memoryStick, msProtect))) {
                cerr << "session Memory Stick Pro could not be attached" << endl;
                return false;
            }
        }
        if (!sessionFolder.empty() && !msProCard) {
            const auto msPath = std::filesystem::path(sessionFolder) / frondMachine::msSibling;
            std::error_code ec;
            if (std::filesystem::is_regular_file(msPath, ec)) {
                const bool attached = frondNative::attachClassicFile(memoryStick, msPath, frondNative::slotCards().msIdentity,
                                                                     !msSwapped, msSwapped && msProtect);
                if (!attached) {
                    cerr << "session Memory Stick sidecar is missing or unreadable" << endl;
                    return false;
                }
            }
        }

        // A changed stick resumes ejected, then goes in below.
        if (msSwapped) {
            if (!memoryStick) {
                cerr << "this device has no Memory Stick slot" << endl;
                return false;
            }
            msCtrlrSwapOnLoad(memoryStick, true);
        }
        soc->SetSd2WriteProtect(frondNative::slotCards().sd2Protected);
        // Only the saved card carries on from the state's SD2 section.
        if (secondCardIn && !sd2Swapped && !soc->Sd2Insert()) {
            cerr << "session second SD card could not be put in" << endl;
            return false;
        }
        if (spitz) {
            socPxa->SetCompactFlashSwapOnLoad(cfSwapped);
            if (cfIn && !socPxa->InsertCompactFlash(frondNative::slotCards().cfProtected)) {
                cerr << "session CF card could not be inserted" << endl;
                return false;
            }
        }
        if (!soc->Load(savestate.size, savestate.data)) {
            cerr << "failed to restore savestate" << endl;
            return false;
        }
        // The Revo Plus's model setting: the Diamond Mako is a Revo Plus with the US locale in its EEPROM.
        if (options.psionModel) {
            if (deviceType != deviceTypePsionRevoPlus) {
                cerr << "--psion-model is for the Psion Revo Plus" << endl;
                return false;
            }
            static_cast<SocRevo*>(soc)->SetLocale(*options.psionModel == "mako" ? 2 : 0);
        }
        if (spitz) {
            const auto& managed = frondNative::managedMicrodriveFolder();
            const auto& generation = frondNative::microdriveGeneration();
            if ((!managed.empty() && !frondNative::settleMicrodrive(managed, *socPxa, generation, true)) ||
                (managed.empty() && !generation.empty())) {
                cerr << "Could not recover the matching Zaurus Microdrive generation" << endl;
                return false;
            }
            socPxa->SetCompactFlashSwapOnLoad(false);
            if (options.compactFlash && !socPxa->InsertCompactFlash(options.compactFlashProtected)) {
                cerr << "CF card could not be inserted" << endl;
                return false;
            }
        }
        if (savestate.size && savestate.data) {
            // A saved machine opened again: its clock moves on by the time it was closed, as a device asleep that
            // long. Runs on guest time, timed runs (--run-for) and scripts keep the saved one so they repeat, as do
            // sessions saved without the time.
            const int64_t now = int64_t(std::time(nullptr));
            if (sessionSavedAt && !options.emulatedTime && !options.runFor && !options.script && now > *sessionSavedAt)
                soc->ForwardClock(uint64_t(now - *sessionSavedAt));
        }
        // A swapped slot is ejected now and its card goes in later, in the guest loop below. The
        // stick's detect line drops here, after the restore, so a guest asleep at the save wakes
        // on it as on a hot eject.
        bool sdInsertPending = false, msInsertPending = false;
        std::optional<uint64_t> sd2InsertEpoch;
        if (sd2Swapped && secondCardIn) sd2InsertEpoch = sdCardStore(1).epoch();
        soc->SetSdWriteProtect(frondNative::slotCards().sdProtected);
        soc->SetSd2WriteProtect(frondNative::slotCards().sd2Protected);
        if (msSwapped) {
            msCtrlrSwapEject(memoryStick);
            msInsertPending = msCtrlrPresent(memoryStick);
        }

        // Physical host keys are up when a session starts. Complete any saved
        // make packets and send break codes, without altering export rollback.
        soc->ReleaseKeyboard();
        if (savestate.data) free(savestate.data);

        if (memoryStick) {
            // A Memory Stick device has no SD slot; its stick only shares the card store. An SD
            // flag an older save kept from that store is dropped instead of checked against it.
            soc->SdEject();
        } else if (sdSwapped) {
            if (socPxa && sdCardInitialized()) socPxa->EjectPalmWifi();
            // The saved card is gone: eject it as a hot eject would; the one there now goes in later.
            soc->SdEject();
            sdInsertPending = sdCardInitialized() && sdInsertOnSwap;
        } else if (auto* zodiac = dynamic_cast<SocIMX1*>(soc); zodiac && zodiac->CardSwappedOnLoad()) {
            // The Zodiac found another card than the saved one: in later, as a new card, so the guest
            // sees the slot empty first.
            sdInsertPending = sdCardInitialized();
        } else if (auto* rx = dynamic_cast<SocS3C2442*>(soc); rx && rx->CardSwappedOnLoad()) {
            sdInsertPending = sdCardInitialized();
        } else if (soc->SdInserted()) {
            if (!soc->SdRemount()) {
                cerr << "failed to remount SD card: session and card image do not match" << endl;
                return false;
            }
        } else if (sdCardInitialized() && !embeddedCard && !(socPxa && socPxa->PalmWifiInserted())) {
            soc->SdInsert();
        }
        const uint64_t ejectedAt = soc->GetTime();
        std::optional<uint64_t> awakeAt;
        uint64_t sd2AwakeTime = 0, sd2LastTime = ejectedAt;

        AudioQueue* audioQueue = audioQueueCreate(AUDIO_QUEUE_SIZE);
        soc->SetAudioQueue(audioQueue);
        if (options.experimentalFastAudio && !static_cast<SocPXA*>(soc)->EnableFastAudio()) {
            cerr << "unable to enable low-latency audio" << endl;
            return false;
        }

        MainLoop mainLoop(soc);
        if (options.experimentalFastAudio) mainLoop.SetTimesliceUsec(1000000 / 120);
        // Original follows the clock the guest sets, Faster that clock times its multiplier; --mips is a fixed
        // rate, as is Uncapped.
        if (options.mips) {
            mainLoop.SetFixedMips(*options.mips);
        } else {
            mainLoop.SetSpeed(speed, deviceProfileOriginalHz5(deviceType));
        }
        mainLoop.SetEmulatedTime(options.emulatedTime);
        // The rx1950 idles between UI bursts that can run past real time; up to a second of lag is made up then.
        if (dynamic_cast<SocS3C2442*>(soc)) mainLoop.SetCatchUpUsec(1000000);

        Rotation rotation = Rotation::portrait_0;
        // The view turns with the guest OS's orientation (the Zodiac, unless --view-turn window). The
        // chosen rotation (Rotate) goes on top. Until the guest's is known, landscape, which it starts in.
        const bool followGuest = soc->FrameQuarterTurn() && !options.viewFollowsWindow;
        unsigned guestOrientation = 0;
        AttentionThrottle attention;
        // The button bar draws the LED only where the device has one.
        const auto* attentionProfile = deviceProfile5(soc->GetDeviceType());
        const uint8_t ledColours = attentionProfile ? attentionProfile->capabilities.ledColours : 0;
        const bool spitzSwivelled = spitz && soc->SpitzSwivelled();
        bool spitzPortrait = spitzSwivelled;
        int guestTurns = 0;

        float scale = options.windowScale.value_or(options.smallWindow ? 1.f : 0.f);

        const JogPlacement jog = options.hideJogControls ? JogPlacement::hidden
                                                         : options.jogPlacement.value_or(JogPlacement::screen);
        // The display settings, controlView and fitted belong to the SDL thread once the
        // guest thread starts; the display command changes them through it.
        // The game controller drawn at start: the one the start option asks for, else the session's.
        // The guest thread follows what the SoC really has from then on (an attach can be refused).
        // Host serial, infrared or USB set for the machine hold the connector, so they win over
        // the game controller (the session's or --gamepad): it stays detached and shows as in use.
        const bool hostHoldsConnector = serialConfig.kind != HostSerial::Kind::off || serialModem || serialPrinter || infraredPhone || infraredPrinter ||
                                        infraredConfig.kind != HostSerial::Kind::off || usbConfig.kind != HostSerial::Kind::off;
        if (hostHoldsConnector && soc->GamepadSupported() && (soc->GamepadAttached() || options.gamepad.value_or(false))) {
            soc->AttachGamepad(false);
            cerr << "game controller: detached, host serial, infrared or USB has the connector" << endl;
        }
        const bool gamepadAtStart = soc->GamepadSupported() && !hostHoldsConnector &&
                                    options.gamepad.value_or(soc->GamepadAttached());
        DisplaySettings display{options.windowFit, options.smoothLcd, !options.hideKeyboard, jog, gamepadAtStart,
                                options.jogLandscape.value_or(JogLandscape::beside)};
        DeviceControlView controlView = deviceType == deviceTypeTG50
            ? deviceControlView(display.keyboard, display.jog) : DeviceControlView{};
        if (spitz) controlView.zaurus = spitzSwivelled ? ZaurusStyle::view : ZaurusStyle::clamshell;
        if (revo) {
            controlView.revo = revoVariant(deviceType, *static_cast<SocRevo*>(soc));
            controlView.keyboard = display.keyboard;
        }
        controlView.gamepad = display.gamepad;
        display.buttons = !options.hideButtons;
        controlView.bare = !display.buttons;
        if (deviceType == deviceTypeTG50) controlView.jogLandscape = display.jogLandscape;
        // A device with two arrangements starts with its controls around the screen; a fitted
        // window then puts them around when landscape and below when portrait, again after each resize.
        controlView = deviceControlViewForWindow(deviceControls(deviceType, controlView), controlView, 0, 0);
        // The TG50 with the game controller attached splits it either side of the screen when
        // rotated to landscape and puts it below in portrait, whatever the window's shape.
        auto tg50Pad = [&] { return deviceType == deviceTypeTG50 && controlView.gamepad; };
        auto arrangeForRotation = [&](Rotation shown) {
            if (deviceType != deviceTypeTG50) return;
            const bool landscape = shown == Rotation::landscape_90 || shown == Rotation::landscape_270;
            controlView.arrangement = tg50Pad() && landscape ? DeviceControlArrangement::around : DeviceControlArrangement::below;
        };
        // The Zaurus panel is wired in portrait. The clamshell view turns it a quarter.
        // The TG50 can't turn its screen, and it's square: with the game controller, landscape puts
        // the grips either side of the upright LCD instead of turning the frame.
        auto frameRotation = [&](Rotation shown) {
            if (spitz && !spitzPortrait && !options.viewFollowsWindow)
                return Rotation((int(shown) + 1) % 4);
            const bool landscape = shown == Rotation::landscape_90 || shown == Rotation::landscape_270;
            return tg50Pad() && landscape ? Rotation::portrait_0 : shown;
        };
        arrangeForRotation(rotation);
        bool fitted = options.windowFit != WindowFit::none;
        // The window is named after the machine: its session file's name, or the device without one.
        const string windowTitle = !sessionFolder.empty()
            ? std::filesystem::path(options.norOrSession).stem().string()
            : string(deviceProfile5(deviceType)->displayName);
#if defined(__linux__) && !defined(__ANDROID__)
        struct sigaction terminate{};
        const bool savedTerminate = sigaction(SIGTERM, nullptr, &terminate) == 0;
#endif
        SDL_Window* window = initSdl(windowTitle.c_str(), displayConfiguration, scale, frameRotation(rotation),
                                     deviceControls(deviceType, controlView), controlView, fitted,
                                     options.windowHidden);
#if defined(__linux__) && !defined(__ANDROID__)
        // Keep SDL's SIGINT cleanup and restore the process's SIGTERM disposition.
        if (savedTerminate) sigaction(SIGTERM, &terminate, nullptr);
#endif
        if (!window) {
            cerr << "failed to init SDL" << endl;
            return false;
        }
        auto arrangeForWindow = [&] {
            if (!fitted || tg50Pad()) return;
            int w = 0, h = 0;
            SDL_GetWindowSize(window, &w, &h);
            controlView = deviceControlViewForWindow(deviceControls(deviceType, controlView), controlView, w, h);
        };
        arrangeForWindow();
        // The rotation drawn and mapped for a chosen one: the Zodiac's panel stands upright in a
        // portrait window. Belongs to the SDL thread; input gets it with each layout.
        auto rotationForWindow = [&](Rotation chosen) {
            int w = 0, h = 0;
            SDL_GetWindowSize(window, &w, &h);
            return windowRotation(frameRotation(chosen), soc->FrameQuarterTurn() && !followGuest, fitted, w, h);
        };
        Rotation drawnRotation = rotationForWindow(rotation);

        auto sdlRenderer =
            make_unique<SdlRenderer>(window, soc, scale, displayConfiguration, drawnRotation, options.smoothLcd,
                                         options.windowFit, options.windowBackground, controlView);
        SdlEventHandler sdlEventHandler(soc, scale, displayConfiguration, drawnRotation, controlView);
        // The replay whose Power holds the handler has; a new one lets go of them.
        uint64_t replaySeen = replay.Id();
        sdlEventHandler.SetLayout(sdlRenderer->Layout(), fitted);
        // The guest thread's copy of fitted, for the layouts the SDL thread sends it.
        bool inputFitted = fitted;

        // --low-latency-queue gives any device the --fast-audio queue limits without the preview.
        const bool queueOnly = options.lowLatencyQueue && !options.experimentalFastAudio;
        const bool lowLatencyQueue = options.experimentalFastAudio || queueOnly;
        // Low-latency limits are counted in host periods: 512 frames on the desktop, more where
        // the host takes frames in bursts, as Android's mixer does. The preview may hold 12.
        const uint32_t audioPeriod = options.audioPeriod;
        if (lowLatencyQueue) audioQueueEnsureCapacity(audioQueue, size_t(audioPeriod) * 12 + 1024);
        if (options.experimentalFastAudio) static_cast<SocPXA*>(soc)->SetFastAudioPeriod(audioPeriod);
        // The Zodiac's MIDI music through a SoundFont, mixed on the audio callback's thread, and to a MIDI output
        // on its own thread. Declared before the driver, and the mixer cleared at the end of the scope, so the
        // callback never runs into a freed synth; the MIDI out before the synth, whose helper may feed it.
        auto* const zodiacMusic = dynamic_cast<SocIMX1*>(soc);
        // The music's clock on the guest audio playing, for both; it outlives them and the mixer.
        GuestAudioClock musicClock;
        std::unique_ptr<ZodiacMidiOut> midiOut;
        if (zodiacMusic && zodiacMusic->MusicHooksOn() && options.musicMidiOut) {
            std::string opened = "the app's MIDI output", error;
#ifndef __ANDROID__
            auto port = zodiacOpenMidiPort(*options.musicMidiOut, opened, error);
            constexpr uint64_t lookaheadNs = 0;
#else
            // MidiInputPort.send schedules by timestamp, so messages go a little ahead.
            auto port = zodiacAndroidMidiPort();
            constexpr uint64_t lookaheadNs = 20000000;
#endif
            if (port) {
                midiOut = std::make_unique<ZodiacMidiOut>(std::move(port), lookaheadNs);
                cerr << "--music-midi-out: music to " << opened << endl;
            } else {
                cerr << "--music-midi-out: " << error << endl;
            }
        }
        std::unique_ptr<ZodiacMusicSynth> musicSynth;
        SdlAudioDriver audioDriver(soc, audioQueue, lowLatencyQueue, audioPeriod);
        struct ClearMixerAtEnd {
            SdlAudioDriver& driver;
            ~ClearMixerAtEnd() { driver.ClearMixer(); }
        } clearMixerAtEnd{audioDriver};
        const auto noSynth = [](const std::string& why) { cerr << "--music-soundfont: " << why << endl; };
        if (zodiacMusic && options.musicSoundFont && zodiacMusic->MusicHooksOn()) {
            if (options.disableAudio) {
                noSynth("no audio");
            } else if (musicSynth = std::make_unique<ZodiacMusicSynth>(); !musicSynth->loadFile(*options.musicSoundFont)) {
                musicSynth.reset();
                noSynth("can't read " + *options.musicSoundFont + " as a SoundFont");
            } else {
                musicSynth->attach(&zodiacMusic->MusicHooks());
                if (midiOut) musicSynth->tap([out = midiOut.get()](const zodiac_music::Event& e) { out->offer(e); });
                musicSynth->setClock(&musicClock);
                musicSynth->setSongDelay(zodiac_music::dalTickNs);
                musicSynth->start();
                audioDriver.SetMixer([synth = musicSynth.get(), sink = &zodiacMusic->PcmSink()](
                                         int16_t* frames, size_t count, const AudioQueueSpan& span) {
                    synth->setDeviceGain(sink->gain.load(std::memory_order_relaxed));
                    synth->mix(frames, count, span, GuestAudioClock::steadyNs());
                });
            }
        }
        // MIDI out alone: the callback only runs the clock.
        if (midiOut && !musicSynth && !options.disableAudio)
            audioDriver.SetMixer([clock = &musicClock](int16_t*, size_t count, const AudioQueueSpan& span) {
                clock->run(span, count, GuestAudioClock::steadyNs());
            });
        if (!options.disableAudio) audioDriver.Start();
        if (musicSynth && !audioDriver.Running()) {
            audioDriver.ClearMixer();
            musicSynth.reset();
            noSynth("no audio device");
        }
        const bool synthTakes = musicSynth != nullptr;
        if (midiOut) {
            // Straight from the hooks when no synth's helper hands it the events.
            if (!synthTakes) midiOut->attach(&zodiacMusic->MusicHooks());
            // Timed by the guest audio playing; with no audio device, by the host clock alone.
            // The synth lag stays 0: a hardware synth's own lag is a few ms. A setting would go here.
            if (audioDriver.Running()) midiOut->setReference(&musicClock);
            midiOut->setSongDelay(zodiac_music::dalTickNs);
            midiOut->start();
        }
        // Nobody takes the music events: print them with --music-hooks, else the hooks go off.
        if (zodiacMusic && zodiacMusic->MusicHooksOn() && !synthTakes && !midiOut &&
            (options.musicSoundFont || options.musicMidiOut)) {
            zodiacMusic->SetMusicHooks(options.musicHooks, true);
            cerr << "Zodiac music: " << (options.musicHooks ? "printing the music calls" : "music hooks off") << endl;
        }
        // The SoundFont or the MIDI output plays the music, so the guest's FM is left out of the sound.
        if (zodiacMusic && (synthTakes || midiOut)) zodiacMusic->SetFmMuted(true);
        // Only the MIDI output plays the music: when its port fails, the FM comes back.
        bool fmBackOnPortFail = zodiacMusic && midiOut && !synthTakes;

        commands::Register();
        if (!options.runFor && !options.desktopSocket) cli::Start(options.script);
        const uint64_t startedAt = timestampUsec();
        auto* const zodiac = dynamic_cast<SocIMX1*>(soc);
        auto* const rx1950Soc = dynamic_cast<SocS3C2442*>(soc);
        auto* const z22Soc = dynamic_cast<SocPalmZ22*>(soc);
        const Imx1MachineCheapStatus zodiacStart = zodiac ? zodiac->Status() : Imx1MachineCheapStatus{};
        // The Zodiac's and the rx1950's speed figures over 5 s windows, made here on the SDL thread.
        std::unique_ptr<ZodiacSpeed> zodiacSpeed = zodiac ? std::make_unique<ZodiacSpeed>(5000000)
            : rx1950Soc ? std::make_unique<ZodiacSpeed>(5000000, "rx1950 speed") : nullptr;
        uint64_t replayStartedAt = options.emulatedTime ? soc->GetTime() / 1000 : startedAt;
        commands::Context commandContext{
            .soc = soc, .mainLoop = mainLoop, .audioDriver = audioDriver, .rotation = Rotation::portrait_0,
            .replay = replay, .replayStartedAt = replayStartedAt, .emulatedTime = options.emulatedTime,
            .screenWidth = displayConfiguration.width,
            .screenHeight = displayConfiguration.height + displayConfiguration.graffitiHeight};
        commandContext.testPalmWifi = options.testPalmWifi;
        commandContext.replayClockLast = replayStartedAt;
        if (rx1950Soc) commandContext.speedLimitHz = soc->FollowHz();
        commandContext.speedPending = zodiac != nullptr;
        commandContext.sessionFolder = sessionFolder;
        commandContext.sessionPath = sessionPath;

        // The endpoint opens after the session loads, so a restore starts detached.
        SdlMicrophone microphone;
        commandContext.microphone = &microphone;
        const bool hasMicrophone = deviceProfile5(deviceType) && deviceProfile5(deviceType)->capabilities.microphone;
        microphone.detach = [&] { if (hasMicrophone) soc->SetMicrophoneSource(nullptr); };
        const auto microphoneSource = microphone.Source();
        microphone.prepare = [&] {
            if (!hasMicrophone) return false;
            soc->SetMicrophoneSource(&microphoneSource);
            return !soc->PowerSleeping();
        };
        microphone.awake = [&] { return hasMicrophone && !soc->PowerSleeping(); };
        // The camera's source starts as the test pattern; the frontend picks another.
        HostCamera camera;
        const bool hasCamera = deviceProfile5(deviceType) && deviceProfile5(deviceType)->frontend.camera;
        if (hasCamera) {
            commandContext.camera = &camera;
            camera.attach = [&](const CameraSource* source) {
                auto* machine = static_cast<SocPXA*>(soc);
                if (machine->PowerSleeping()) return false;
                machine->SetCameraSource(source);
                return true;
            };
            camera.detach = [&] { static_cast<SocPXA*>(soc)->SetCameraSource(nullptr); };
        }
        HostSerial serial;
        commandContext.serial = &serial;
        SerialModem modem;
        commandContext.modem = &modem;
        SerialPrinter printer;
        commandContext.serialPrinter = &printer;
        const auto& capabilities = deviceProfile5(deviceType)->capabilities;
        if (soc->GetDeviceType() == DeviceType5::deviceTypeTX || deviceProfileIsE2Board5(soc->GetDeviceType()) ||
            soc->GetDeviceType() == DeviceType5::deviceTypeTG50) {
            commandContext.serialUart = static_cast<SocPXA*>(soc)->GetSerialUart();
            commandContext.serialRoute = static_cast<SocPXA*>(soc)->GetSerialRoute();
        }
        commandContext.serialPort = soc->SerialHostPort();
        if (serialConfig.kind != HostSerial::Kind::off) {
            if (!capabilities.serial) {
                cerr << "--serial is not available on this device" << endl;
                return false;
            }
            if (!(commandContext.serialPort
                      ? serial.Start(commandContext.serialPort, serialConfig, commandContext.serialError)
                      : serial.Start(commandContext.serialUart, serialConfig, commandContext.serialError, commandContext.serialRoute)))
                cerr << "serial: " << commandContext.serialError << endl;
            cout << "serial: " << serial.Describe() << endl;
        }
        if (serialModem) {
            if (!capabilities.modem) {
                cerr << "--serial modem: this device has no modem" << endl;
                return false;
            }
            if (!modem.Start(commandContext.serialPort, commandContext.serialError)) {
                cerr << "--serial modem: " << commandContext.serialError << endl;
                return false;
            }
            cout << "serial: " << modem.Describe() << endl;
        }
        if (serialPrinter) {
            if (!printer.Start(commandContext.serialPort, commandContext.serialError)) {
                cerr << "--serial printer: " << commandContext.serialError << endl;
                return false;
            }
            cout << "serial: " << printer.Describe() << endl;
        }
        // --gamepad (the machine setting) wins over the session's at start unless host serial,
        // infrared or USB is set (handled above). It plugs in without the plug-in pulse and
        // identifies on its first press, as one plugged in while the CLIÉ was off.
        if (options.gamepad && !hostHoldsConnector && soc->GamepadSupported() && *options.gamepad != soc->GamepadAttached() &&
            !soc->AttachGamepad(*options.gamepad, false))
            cerr << "game controller: the connector is in use" << endl;
        HostInfrared infrared;
        commandContext.infrared = &infrared;
        // The board's infrared port where it gives one, else the PXA's IR UART.
        auto* const infraredPort = soc->InfraredHostPort();
        auto* const infraredPxa = infraredPort ? nullptr : static_cast<SocPXA*>(soc);
        if (infraredPhone) {
            if (!capabilities.irPhone) commandContext.infraredError = "This device has no infrared phone.";
            if (!capabilities.irPhone || !(infraredPort ? infrared.StartPhone(infraredPort,commandContext.infraredError)
                                                    : infrared.StartPhone(infraredPxa,commandContext.infraredError))) {
                cerr << "infrared: " << commandContext.infraredError << endl; return false;
            }
            cout << "infrared: " << infrared.Describe() << endl;
        } else if (infraredPrinter) {
            if (!capabilities.infrared) commandContext.infraredError = "This device has no infrared port.";
            if (!capabilities.infrared || !(infraredPort ? infrared.StartPrinter(infraredPort,commandContext.infraredError)
                                                       : infrared.StartPrinter(infraredPxa,commandContext.infraredError))) {
                cerr << "infrared: " << commandContext.infraredError << endl; return false;
            }
            cout << "infrared: " << infrared.Describe() << endl;
        } else if (infraredSync) {
            if (!capabilities.infrared || deviceProfileOs5(*deviceProfile5(deviceType)) != DeviceOs5::palmOs)
                commandContext.infraredError = "This device has no IR HotSync.";
            else if (infraredPort ? infrared.StartSync(infraredPort,commandContext.infraredError)
                                  : infrared.StartSync(infraredPxa,commandContext.infraredError))
                commandContext.infraredError.clear();
            if (!infrared.SyncMode()) { cerr << "infrared: " << commandContext.infraredError << endl; return false; }
            cout << "infrared: " << infrared.Describe() << endl;
        } else if (infraredConfig.kind != HostSerial::Kind::off) {
            if (!capabilities.infrared ||
                !(infraredPort ? infrared.Start(infraredPort,infraredConfig,commandContext.infraredError)
                               : infrared.Start(infraredPxa,infraredConfig,commandContext.infraredError))) {
                cerr << "infrared: " << commandContext.infraredError << endl; return false;
            }
            cout << "infrared: " << infrared.Describe() << endl;
        }
        if (options.bluetooth) {
            const auto& path=*options.bluetooth;
            if (!capabilities.bluetooth ||
                (path!="off" && (!frondPosix::IsAbsolutePath(path) || path.find(char(0))!=string::npos))) {
                cerr << "--bluetooth needs off or an absolute virtual controller Unix socket path on a TX, E2, Zire 72, TG50 or Zodiac" << endl;return false;
            }
            if (!soc->SetBluetooth(path=="off"?string():path,commandContext.bluetoothError)) {
                cerr << "bluetooth: " << commandContext.bluetoothError << endl;return false;
            }
            cout << "bluetooth: " << soc->BluetoothState() << endl;
        }
        UsbHostBridge usb;
        commandContext.usb = &usb;
        if (zaurusUsbProbe) {
            auto* pxa = dynamic_cast<SocPXA*>(soc);
            const bool started = options.zaurusUsbNetworkProbe || options.zaurusPcLinkFiles
                ? usb.StartZaurusNetworkProbe(pxa, commandContext.usbError, uint16_t(options.zaurusPcLinkFiles.value_or(0)))
                : usb.StartZaurusProbe(pxa, options.zaurusUsbStorageProbe || storageWriteCheck.has_value(),
                                       commandContext.usbError);
            if (!started) {
                cerr << "usb: " << commandContext.usbError << endl;
                return false;
            }
            if (storageWriteCheck && !usb.ArmStorageWriteCheck(std::move(*storageWriteCheck))) {
                cerr << "Could not arm the Zaurus Drive write check." << endl;
                return false;
            }
        } else if (usbCable || usbConfig.kind != HostSerial::Kind::off) {
            if (!capabilities.usb) {
                cerr << "--usb needs a Palm TX, Tungsten E2, Zire 72, TG50, Zodiac or iPAQ rx1950" << endl;
                return false;
            }
            const bool network = UsbHostBridge::NetworkLink(soc);
            if (network != usbCable) {
                cerr << (network ? "--usb on the rx1950 takes on or off: its USB is a network link with no endpoint"
                                 : "--usb on is only for the rx1950; use pty, tcp:PORT or unix:PATH") << endl;
                return false;
            }
            if (usbCable ? !usb.StartCable(soc, commandContext.usbError) : !usb.Start(soc, usbConfig, commandContext.usbError))
                cerr << "usb: " << commandContext.usbError << endl;
            cout << "usb: " << usb.Describe() << endl;
        } else if (capabilities.usb) {
            usb.Start(soc, usbConfig, commandContext.usbError);  // off: cable as without USB
        }

        unique_ptr<DesktopControl> desktop;
        if (options.desktopSocket) {
            desktop = make_unique<DesktopControl>(*options.desktopSocket, !options.disableAudio,
                                                  options.saveOnDisconnect.value_or(string()));
            SDL_SetWindowTitle(window, windowTitle.c_str());
        }

        uint64_t lastSpeedDump = startedAt;
        bool waitForPreviewAudio = false;
        // Queue-only mode counts as playing while changing frames were pushed in the last
        // 100 ms (host time, usec). Silence or a constant level keeps the normal limits.
        uint64_t queueOnlySounding = audioQueueAccounting(audioQueue).nonSilent, queueOnlySoundAt = 0;
        bool queueOnlyHadSound = false;
        uint64_t lastAudioUnderruns = audioDriver.GetUnderrunCount();
        auto reportAudioUnderruns = [&]() {
            const auto underruns = audioDriver.GetUnderrunCount();
            if (underruns != lastAudioUnderruns && options.experimentalFastAudio)
                static_cast<SocPXA*>(soc)->NotifyFastAudioUnderrun();
            // Console output can block; keep it out of the audio callback.
            for (; lastAudioUnderruns < underruns; ++lastAudioUnderruns)
                cout << "audio underrun" << endl;
        };

        // Two threads from here on. This one, which made the window, owns SDL: events, the
        // renderer, the window and audio device calls. The guest thread owns the SoC and
        // runs the loop below; everything that reaches the guest, input included, happens
        // on it in the same order and at the same points as with one thread. RenderLink
        // carries SDL events to it in order and its LCD frames back.
        RenderLink link(soc->FrameQuarterTurn() ? displayConfiguration.height : displayConfiguration.width,
                        soc->FrameQuarterTurn() ? displayConfiguration.width : displayConfiguration.height);
        // Rows in a handed-over frame, for uploading a whole one again: the Zodiac's panel has 480.
        const uint32_t frameRows = soc->FrameQuarterTurn() ? displayConfiguration.width : displayConfiguration.height;
        // Game controllers are opened, closed and rumbled on this thread; the guest thread asks for it.
        HostControllers hostControllers;
        sdlEventHandler.SetHostControllers(&hostControllers);
        link.beforeEvent = [&](const SDL_Event& event) {
            hostControllers.Notice(event);
            microphone.AppEventOnDeviceThread(event.type);
            camera.AppEvent(event.type);
#ifndef __ANDROID__
            if (event.type == SDL_WINDOWEVENT) {
                if (event.window.event == SDL_WINDOWEVENT_MINIMIZED || event.window.event == SDL_WINDOWEVENT_HIDDEN)
                    { microphone.AppEventOnDeviceThread(SDL_APP_WILLENTERBACKGROUND); camera.AppEvent(SDL_APP_WILLENTERBACKGROUND); }
                if (event.window.event == SDL_WINDOWEVENT_RESTORED || event.window.event == SDL_WINDOWEVENT_SHOWN)
                    microphone.AppEventOnDeviceThread(SDL_APP_DIDENTERFOREGROUND);
            }
#ifdef _WIN32
            if (event.type == SDL_MOUSEBUTTONDOWN && options.windowHidden) focusEmbeddedWindow(window);
#endif
#endif
        };
        sdlEventHandler.SetDirectCapture(false);
#ifdef __ANDROID__
        // Android uses the control socket but has no desktop shortcuts for the Zaurus.
        if (!spitz)
#endif
        if (desktop) sdlEventHandler.SetShortcutSink([&](const string& name) { desktop->event("shortcut", name); });
        // The controller map from --controller-map and the desktop's controller-map, on the guest thread like the events.
        if (const auto* profile = deviceProfile5(soc->GetDeviceType())) {
            if (options.controllerMap) sdlEventHandler.SetControllerMap(decodeControllerMap(*options.controllerMap, *profile));
            commandContext.setControllerMap = [&sdlEventHandler, profile](const string& text) {
                sdlEventHandler.SetControllerMap(decodeControllerMap(text, *profile));
                return sdlEventHandler.GetControllerMap().encode();
            };
        }
        commandContext.setAppActive = [&sdlEventHandler](bool active) { sdlEventHandler.SetAppActive(active); };
        commandContext.windowId = [&]() {
            string id;
            link.Call([&] { id = nativeWindowId(window); });
            return id;
        };
        commandContext.showWindow = [&]() { link.Call([&] { SDL_ShowWindow(window); }); };
        commandContext.windowLayout = [&]() {
            string text;
            link.Call([&] {
                int windowWidth = 0, windowHeight = 0;
                SDL_GetWindowSize(window, &windowWidth, &windowHeight);
                const auto& layout = sdlRenderer->Layout();
                if (windowWidth > 0 && windowHeight > 0)
                    text = to_string(layout.x) + " " + to_string(layout.y) + " " + to_string(layout.width) + " " +
                           to_string(layout.height) + " " + to_string(windowWidth) + " " + to_string(windowHeight);
            });
            return text;
        };
        // The rumble setting from the desktop, set on the guest thread and read by the loop that drives the controllers.
        std::atomic<bool> rumbleOff{options.disableRumble};
        commandContext.setRumble = [&rumbleOff](bool on) { rumbleOff.store(!on); };
        // Display changes from the guest thread wait here for the SDL thread.
        mutex displayMutex;
        optional<DisplayChange> displayRequest;
        commandContext.changeDisplay = [&](const DisplayChange& change) {
            {
                lock_guard<mutex> lock(displayMutex);
                if (displayRequest) displayRequest->Merge(change);
                else displayRequest = change;
            }
            link.Wake();
        };
        audioDriver.SetDeviceThread([&](const function<void()>& work) { link.Call(work); });

        microphone.SetDeviceThread([&](const function<void()>& work) { link.Call(work); });

        // SDL thread state: what it drew last, whether the app is hidden, and whether the
        // window needs drawing again (redraw) or the whole frame uploaded again (redrawAll).
        bool appBackground = false;
        DeviceKeyMask shownButtons = 0;
        DeviceStick shownStick{};
        bool shownLcd = true;
        bool redraw = false, redrawAll = false;
        Rotation shownRotation = rotation;
        // A new renderer or rotation waits while the app is in the background, as Android
        // may have no surface to draw on until it is back.
        bool rebuild = !sdlRenderer->Valid(), rendererFailed = false;
        optional<Rotation> rotationPending;
        // A new renderer starts blank; draw the last frame into it at once. Returns false
        // when SDL couldn't make one, to try again on the next wake. Its layout carries the
        // shown controls and fit, so input on the guest thread matches what it draws.
        auto newRenderer = [&](optional<Rotation> rotated) {
            sdlRenderer.reset();
            arrangeForWindow();
            // A window that turned between portrait and landscape can turn the Zodiac's panel.
            const Rotation drawn = rotationForWindow(shownRotation);
            sdlRenderer = make_unique<SdlRenderer>(window, soc, scale, displayConfiguration, drawn,
                                                   display.smooth, display.fit, options.windowBackground, controlView);
            if (!sdlRenderer->Valid()) {
                if (!rendererFailed) cerr << "failed to create renderer: " << SDL_GetError() << endl;
                rendererFailed = true;
                return false;
            }
            rendererFailed = false;
            if (rotated || drawn != drawnRotation) rotated = drawn;
            drawnRotation = drawn;
            link.PushLayout(sdlRenderer->Layout(), rotated,
                            [&sdlEventHandler, &inputFitted, view = controlView, scale, fitted] {
                                sdlEventHandler.SetView(view, scale);
                                inputFitted = fitted;
                            });
            redrawAll = true;
            return true;
        };

        // Draws what the guest thread published since the last draw. In the background the
        // draw stays pending, so the newest frame is drawn on return. A draw with no new
        // frame and nothing changed is skipped.
        auto drawPending = [&]() {
            if (appBackground || !sdlRenderer->Valid()) return;
            RenderDrawState draw;
            const bool taken = link.TakeDraw(draw);
            if (draw.zaurus) {
                const auto style = draw.zaurus->folded ? ZaurusStyle::view : ZaurusStyle::clamshell;
                if (controlView.zaurus != style || spitzPortrait != draw.zaurus->portrait) {
                    controlView.zaurus = style;
                    spitzPortrait = draw.zaurus->portrait;
                    if (!fitted)
                        sdlResizeWindow(window, displayConfiguration, scale, frameRotation(shownRotation),
                                        deviceControls(deviceType, controlView), controlView);
                    rebuild = !newRenderer(shownRotation);
#ifdef __ANDROID__
                    frondGuestOrientationChanged(spitzPortrait ? 1 : 2);
#endif
                }
            }
            if (draw.revo && controlView.revo != *draw.revo) {
                controlView.revo = *draw.revo;
                rebuild = !newRenderer(shownRotation);
            }
            if (!taken && !redraw && !redrawAll) return;
            if (!taken) {
                draw.buttons = shownButtons;
                draw.stick = shownStick;
                draw.lcdEnabled = shownLcd;
            }
            if (!draw.pixels && !draw.redraw && !redraw && !redrawAll && draw.buttons == shownButtons && draw.stick == shownStick &&
                draw.lcdEnabled == shownLcd)
                return;
            shownButtons = draw.buttons;
            shownStick = draw.stick;
            shownLcd = draw.lcdEnabled;
            if (!sdlRenderer->Valid()) return;
            if (redrawAll) {
                sdlRenderer->RepaintControls();
                draw.pixels = link.FrontFrame();
                draw.firstDirtyLine = 0;
                draw.lastDirtyLine = frameRows - 1;
            }
            redraw = redrawAll = false;
            const uint64_t renderStart = zodiacSpeed ? timestampUsec() : 0;
            sdlRenderer->Render(draw.pixels, draw.firstDirtyLine, draw.lastDirtyLine, draw.lcdEnabled,
                                draw.buttons, draw.stick);
            if (draw.pixels) inputTrace::presented();
            if (zodiacSpeed) zodiacSpeed->Drawn(draw.pixels != nullptr, timestampUsec() - renderStart);
        };

        auto guestLoop = [&]() {
            DrawGate gate;
            vector<RenderLink::Input> inputs;
            bool gamepadShown = gamepadAtStart;
            bool wasHeadless = false;
            FrondPerformance performance(mainLoop.GetTimesliceSizeUsec());
#ifdef __ANDROID__
            cout << "FrondCore scheduling: " << performance.Description() << endl;
#endif
            // Snapshots are taken on the SDL thread once it has drawn the newest frame.
            auto snapshot = [&](const char* path, bool& blank) {
                bool saved = false;
                link.Call([&] {
                    drawPending();
                    saved = sdlRenderer->SaveFramebuffer(path, blank);
                });
                return saved;
            };

            // FROND_FRAME_TRACE=FILE: a line per frame handed over: host time, guest time and the host time the
            // guest's time stands for (the end of the last slice in real time), in microseconds.
            FILE* frameTrace = getenv("FROND_FRAME_TRACE") ? fopen(getenv("FROND_FRAME_TRACE"), "w") : nullptr;
            if (frameTrace) setvbuf(frameTrace, nullptr, _IOLBF, 0);
            // Hands the frame to the SDL thread; it uploads and presents it.
            ZaurusSwivel swivel(spitzSwivelled, displayConfiguration.width, displayConfiguration.height);
            const uint32_t* lastSpitzFrame = nullptr;
            optional<RevoVariant> revoShown = controlView.revo;
            auto handOff = [&](bool headless) {
                if (headless) return;
                const uint64_t handoffStart = zodiacSpeed ? timestampUsec() : 0;
                const bool lcdEnabled = soc->LcdEnabled();
                uint32_t firstDirtyLine = 0, lastDirtyLine = 0;
                const uint32_t* frame = soc->GetPendingFrame(firstDirtyLine, lastDirtyLine);
                optional<ZaurusViewState> zaurus;
                // A reset that takes a new locale changes the Revo Plus's legends.
                optional<RevoVariant> revoArt;
                if (revo && revoVariant(deviceType, *static_cast<SocRevo*>(soc)) != revoShown)
                    revoArt = revoVariant(deviceType, *static_cast<SocRevo*>(soc));
                if (spitz) {
                    if (frame) lastSpitzFrame = frame;
                    const bool wasHolding = swivel.HoldFrame();
                    const bool wasPortrait = swivel.Portrait();
                    zaurus = swivel.Update(soc->GetTime(), frame, lcdEnabled);
                    if (swivel.HoldFrame() && swivel.Portrait() == wasPortrait) {
                        frame = nullptr;
                        soc->ResetPendingFrame();
                    } else if (wasHolding) {
                        frame = lastSpitzFrame;
                    }
                }
                DeviceKeyMask buttons = sdlEventHandler.PressedButtons();
                // The pad's Hold slide stays over while it's on.
                if (soc->GamepadHold()) buttons |= deviceKeyBit(keyIdPadHold);
                DeviceStick stick = sdlEventHandler.Stick();
                stick.lamp = attention.Shown().ledColour;
                stick.lampShown = ledColours != 0;
                if (spitz) {
                    SpitzPowerState power{};
                    static_cast<SocPXA*>(soc)->GetSpitzPower(power);
                    stick.lamp = uint8_t(power.chargeLed) | (uint8_t(power.diskLed) << 1);
                }
                const bool redrawRequested = sdlEventHandler.RedrawRequested() || zaurus.has_value() || revoArt.has_value();
                if (gate.Pass(frame != nullptr, redrawRequested, buttons, lcdEnabled, stick)) {
                    link.Publish(frame, firstDirtyLine, lastDirtyLine, lcdEnabled, buttons, redrawRequested, stick, zaurus, revoArt);
                    if (revoArt) revoShown = revoArt;
                    if (frame) inputTrace::published();
                    if (frame && frameTrace)
                        fprintf(frameTrace, "%llu %llu %llu\n", (unsigned long long)timestampUsec(),
                                (unsigned long long)(soc->GetTime() / 1000), (unsigned long long)mainLoop.VirtualTimeUsec());
                    soc->ResetPendingFrame();
                }
                if (zodiacSpeed && frame) zodiacSpeed->HandedOver(timestampUsec() - handoffStart);
            };
            // The Zodiac hands each slice's frame over when the next slice is due, a fixed time after the guest
            // drew it, so frames reach the window at the guest's pace. Handed over as soon as the emulation ends,
            // a frame comes early by however long the host had left of the slice, which changes from slice to
            // slice and makes even motion judder (Firehammer's scrolling).
            const bool handOffAtSliceEnd = zodiac != nullptr;
#ifdef __ANDROID__
            if (spitz) frondGuestOrientationChanged(spitzSwivelled ? 1 : 2);
#endif
            while (!link.Stopped()) {
                uint64_t now = timestampUsec();
                performance.BeginWork();
                if (options.runFor && now - startedAt >= uint64_t(*options.runFor) * 1000000) {
                    auto* revoSoc = dynamic_cast<SocRevo*>(soc);
                    cout << "bounded run complete; PC=0x" << hex
                         << (soc->GetCpu() ? cpuGetRegExternal(soc->GetCpu(), 15)
                             : revoSoc ? revoSoc->Machine().pc() : z22Soc ? z22Soc->Pc() : 0) << dec
                         << ", LCD=" << soc->LcdEnabled() << endl;
                    if (spitz) {
                        cout << "Spitz: " << soc->GetTime() / 1000000 << " ms guest time at "
                             << soc->CoreHz() << " Hz";
                        uint64_t blocks = 0, clocks = 0;
                        if (cpuJitExecutionCounts(soc->GetCpu(), &blocks, &clocks) && clocks)
                            cout << ", Dynarmic ran";
                        cout << endl;
                    }
                    if (revoSoc) {
                        const WindermereMachine& m = revoSoc->Machine();
                        cout << "Psion Revo: " << m.nanoseconds() / 1000000 << " ms guest time in " << (now - startedAt) / 1000
                             << " ms, " << m.cycles() << " clocks (" << m.idleCycles() << " idle), CPU at " << m.runHz()
                             << " Hz, " << m.pollSkips() << " poll skips" << endl;
                    }
                    if (zodiac) {
                        const auto status = zodiac->Status();
                        cout << "zodiac: " << status.retired - zodiacStart.retired << " instructions and "
                             << (status.time.ticks - zodiacStart.time.ticks) * 1000 / 32768 << " ms of guest time in "
                             << (now - startedAt) / 1000 << " ms" << (zodiac->Halted() ? ", stopped" : "") << endl;
                    }
                    break;
                }

                // A stopped machine ends the run like any other fatal error,
                // and nothing is saved over the session.
                if (zodiac && zodiac->Halted())
                    throw runtime_error(string(deviceProfile5(deviceType)->displayName) + ": the machine stopped: " + zodiac->StopText());
                if (rx1950Soc && rx1950Soc->Halted())
                    throw runtime_error("HP iPAQ rx1950: the machine stopped: " + rx1950Soc->StopText());
                if (z22Soc && z22Soc->Halted())
                    throw runtime_error("Palm Z22: the machine stopped: " + z22Soc->StopText());
                if (auto* revoSoc = dynamic_cast<SocRevo*>(soc); revoSoc && revoSoc->Halted())
                    throw runtime_error("Psion Revo: the machine stopped: " + revoSoc->StopText());

                link.TakeInputs(inputs);
                for (const auto& input : inputs) {
                    if (!input.layout) {
                        if (input.event.type == SDL_AUDIODEVICEREMOVED && input.event.adevice.iscapture)
                            microphone.Removed(input.event.adevice.which);
                        traceInputEvent("take", true, input.event);
                        if (input.pointerTime) {
                            desktop->event("pointer-press", std::to_string(*input.pointerTime));
                            continue;
                        }
                        sdlEventHandler.HandleEvent(input.event);
                        continue;
                    }
                    // The SDL thread laid the window out again after a resize or rotation. A
                    // rotation applies here, with the layout made for it.
                    if (input.rotation) sdlEventHandler.SetRotation(*input.rotation);
                    sdlEventHandler.TakeResized();
                    if (input.before) input.before();
                    sdlEventHandler.SetLayout(input.windowLayout, inputFitted);
                    soc->SetFramebufferDirty();
                }
                sdlEventHandler.FollowGamepadAttach();
                sdlEventHandler.ServiceHolds();
                if (sdlEventHandler.QuitRequested()) {
                    if (!desktop) break;
                    desktop->event("close");
                    sdlEventHandler.ClearQuitRequested();
                }

                if (desktop) desktop->microphoneChanged(commandContext);
                // With a background panel, the device menu lets Palm OS finish card notifications
                // without drawing. Leaving that menu for another app still pauses every guest clock,
                // unless the IR printer has a job coming in or a link up: only the guest ends those,
                // so it runs without drawing or sound until they end.
                const bool printing = infrared.PrinterNeedsGuest();
                const bool headless = sdlEventHandler.InBackground() &&
                                      ((capabilities.backgroundPanel && desktop && desktop->PanelVisible()) || printing);
                audioDriver.SetHeadless((capabilities.backgroundPanel || printing) && sdlEventHandler.InBackground());
                // The music's clock stands with the guest's.
                {
                    const bool musicHeld = (sdlEventHandler.InBackground() && !headless) || replay.Paused();
                    musicClock.hold(musicHeld);
                    if (musicSynth) musicSynth->hold(musicHeld);
                    if (midiOut) {
                        midiOut->hold(musicHeld);
                        // Audio off stops the callback: the host clock times the music meanwhile.
                        midiOut->setReference(audioDriver.Playing() ? &musicClock : nullptr);
                        midiOut->poke();
                        if (fmBackOnPortFail && midiOut->portFailed()) {
                            zodiacMusic->SetFmMuted(false);
                            fmBackOnPortFail = false;
                        }
                    }
                }
                if (sdlEventHandler.InBackground() && !headless) {
                    wasHeadless = false;
                    mainLoop.PauseAt(now);
                    if (desktop && desktop->poll(commandContext)) break;
                    usleep(50000);
                    continue;
                }
                if (headless != wasHeadless) mainLoop.PauseAt(now);
                wasHeadless = headless;

                // RPC and CLI controls can enable sound after --no-sound startup.
                // Backpressure must stop all guest clocks together. Suspending just
                // the codec lets DMA and the guest stream deadlines run ahead.
                const bool waitForAudio = !headless && soc->PcmOutputEnabled() && audioDriver.GetAudioBackpressure();
                // A paused input replay holds every guest clock until replay-continue.
                const bool replayPaused = replay.Paused();

                reportAudioUnderruns();
                // SIR peers need character-sized handoffs. A full display slice can
                // consume the original stack's entire discovery receive window.
                bool lowLatencyActive = options.experimentalFastAudio && static_cast<SocPXA*>(soc)->FastAudioActive();
                if (queueOnly) {
                    const auto sounding = audioQueueAccounting(audioQueue).nonSilent;
                    if (sounding != queueOnlySounding) {
                        queueOnlySounding = sounding; queueOnlySoundAt = now; queueOnlyHadSound = true;
                    }
                    lowLatencyActive = queueOnlyHadSound && soc->PcmOutputEnabled() &&
                                       audioQueuePendingSamples(audioQueue) > 0 && now - queueOnlySoundAt < 100000;
                }
                mainLoop.SetTimesliceUsec(infrared.Active() ? 1000 :
                    lowLatencyActive ? 1000000 / 120 : 1000000 / MAIN_LOOP_FPS);

                if (!headless && lowLatencyActive) {
                    const auto pending = audioQueuePendingSamples(audioQueue);
                    if (!waitForPreviewAudio && pending > 6 * audioPeriod) waitForPreviewAudio = true;
                    if (waitForPreviewAudio && pending < 4 * audioPeriod) waitForPreviewAudio = false;
                } else waitForPreviewAudio = false;
                if (hasMicrophone) microphone.Service(soc->MicrophoneDemand());
                if (hasCamera) camera.Service();
                serial.Service();
                modem.Service();
                printer.Service();
                usb.Service();
                infrared.Service();
                if (spitz) swivel.Observe(soc->SpitzSwivelled(), soc->GetTime());
                inputTrace::note("cycle", true, "start");
                if (handOffAtSliceEnd) handOff(headless);
                if (zodiacSpeed) {
                    const uint64_t cycleStart = timestampUsec();
                    mainLoop.Cycle(now, waitForAudio || waitForPreviewAudio || replayPaused);
                    zodiacSpeed->Emulated(timestampUsec() - cycleStart);
                } else {
                    mainLoop.Cycle(now, waitForAudio || waitForPreviewAudio || replayPaused);
                }
                // The music's clock follows the guest audio playing: the queue notes the guest time its frames
                // reached.
                if (musicSynth || midiOut) {
                    audioQueueMark(audioQueue, soc->GetTime());
                    musicClock.noteNewest(soc->GetTime());
                }
                inputTrace::note("cycle", true, "end");
                // The insert half of a swapped slot. A card taken out meanwhile isn't there to insert.
                if (sdInsertPending || msInsertPending || sd2InsertEpoch) {
                    const uint64_t time = soc->GetTime();
                    const bool timedOut = time >= ejectedAt && time - ejectedAt >= swapInsertLimit;
                    if (sdInsertPending || msInsertPending) {
                        if (!awakeAt && !(socPxa && socPxa->PowerSleeping())) awakeAt = time;
                        const bool handled = !sdInsertPending || soc->SdRemovalHandled().value_or(true);
                        if ((awakeAt && time - *awakeAt >= swapInsertDelay && handled) || timedOut) {
                            bool inserted = false;
                            if (sdInsertPending) soc->SdInsert(), inserted = soc->SdInserted();
                            if (msInsertPending) inserted = msCtrlrInsert(memoryStick, true) || inserted;
                            sdInsertPending = msInsertPending = false;
                            if (inserted && desktop) desktop->event("card", "inserted");
                        }
                    }
                    if (sd2InsertEpoch) {
                        // A card taken out, replaced or already put in while waiting supersedes the insert.
                        if (sdCardStore(1).epoch() != *sd2InsertEpoch || soc->Sd2Inserted()) {
                            sd2InsertEpoch.reset();
                        } else {
                            if (!soc->PowerSleeping() && time >= sd2LastTime) sd2AwakeTime += time - sd2LastTime;
                            sd2LastTime = time;
                            if (sd2AwakeTime >= swapInsertDelay || timedOut) {
                                sd2InsertEpoch.reset();
                                if (soc->Sd2Insert() && desktop) desktop->event("card", "sd2-inserted");
                            }
                        }
                    }
                }
                serial.Service();
                modem.Service();
                printer.Service();
                usb.Service();
                infrared.Service();
                for (const auto& message : usb.TakeMessages()) cout << message << endl;


                // The game controller plugged in or out (a command, a session load, a refused start):
                // the window shows it or the keyboard again.
                if (const bool attached = soc->GamepadAttached(); attached != gamepadShown) {
                    gamepadShown = attached;
                    DisplayChange change;
                    change.gamepad = attached;
                    commandContext.changeDisplay(change);
                }
                if (!handOffAtSliceEnd) handOff(headless);
                // A word from the display state, so once a slice. An unknown one (display off) keeps the last.
                if (followGuest) {
                    const unsigned orientation = soc->GuestOrientation();
                    if (orientation && orientation != guestOrientation) {
                        guestOrientation = orientation;
                        guestTurns = guestQuarterTurns(orientation);
                        cout << "guest orientation: " << guestOrientationName(orientation) << endl;
#ifdef __ANDROID__
                        frondGuestOrientationChanged(int(orientation));
#endif
                    }
                }
                // The stick turns with what the player sees: the guest's turn (in the SoC) plus the host's own.
                // Every stick source arrives in window axes, so one offset covers them all.
                soc->SetStickHostTurns(followGuest ? int(commandContext.rotation) : int(sdlEventHandler.DrawnRotation()));
                // The LED and vibrate motor: the app on Android, game controllers on the desktop.
                {
                    SoC::Attention current = soc->GuestAttention();
                    // No rumble while an input replay is paused (or, on the desktop, the window is in the background).
                    if (replayPaused) current.vibrate = false;
                    current.ledColour &= ledColours;
                    bool changed = false;
                    const SoC::Attention& shown = attention.Update(current, timestampUsec(), changed);
#ifdef __ANDROID__
                    if (changed) frondGuestAttentionChanged(shown.ledColour, shown.vibrate, shown.led);
#else
                    const bool on = current.vibrate && !rumbleOff.load() && !sdlEventHandler.InBackground();
                    const bool controller = sdlEventHandler.Rumble(on, timestampUsec());
                    if (desktop) {
                        desktop->rumbleChanged(on && !controller);
                        if (changed) desktop->attentionChanged(shown);
                    }
#endif
                }
                // The Zodiac's and the rx1950's speed line goes to the log on Android, and its figures to
                // speed-state. The rx1950 reports the clock its guest got (its own clock times guest time
                // against real time) against the clock it runs at, as MainLoop's figures don't fit its Run.
                if (zodiacSpeed && zodiacSpeed->Due(now)) {
                    bool sampled = false;
                    if (zodiac) {
                        const auto status = zodiac->Status();
                        uint64_t fmSamples = 0, fmSounding = 0;
                        zodiac->FmSamples(fmSamples, fmSounding);
                        zodiacSpeed->Fm(fmSamples, fmSounding);
                        sampled = zodiacSpeed->Sample(now, status.retired, status.time.ticks, mainLoop.DroppedUsec());
                    } else {
                        auto& machine = rx1950Soc->Machine();
                        sampled = zodiacSpeed->Sample(now, machine.retired(),
                                                      uint64_t(__uint128_t(machine.nanoseconds()) * 32768 / 1000000000),
                                                      mainLoop.DroppedUsec());
                    }
                    if (sampled) {
                        commandContext.speedIps = zodiacSpeed->Ips();
                        if (rx1950Soc) {
                            commandContext.speedLimitHz = soc->FollowHz();
                            commandContext.speedIps = uint64_t(double(commandContext.speedLimitHz) * zodiacSpeed->RealTime());
                        }
                        commandContext.speedDetail = zodiacSpeed->Line();
                        commandContext.speedPending = false;
#ifdef __ANDROID__
                        cout << zodiacSpeed->Line() << endl;
#endif
                    }
                }
                if (!headless) {
                    sdlEventHandler.ClearRedrawRequested();
                    if (replay.Id() != replaySeen) {
                        replaySeen = replay.Id();
                        sdlEventHandler.ReleaseReplayKeys();
                    }
                    const uint64_t replayNow = commands::replayClockUsec(commandContext);
                    replay.Dispatch((replayNow - replayStartedAt) / 1000, *soc, snapshot,
                                    [&](KeyId key, bool down) { return sdlEventHandler.ReplayKey(key, down); });
                }

                if (now - lastSpeedDump > 1000000) {
                    const uint64_t currentIps = mainLoop.GetCurrentIps();
                    const uint64_t currentIpsMax = mainLoop.GetCurrentIpsMax();
                    lastSpeedDump = now;

                    ostringstream s;
                    s << "cp-uarm @ " << fixed << setprecision(2)
                      << static_cast<float>(currentIps) / 1000000 << " MHz, limit "
                      << static_cast<float>(currentIpsMax) / 1000000 << " MHz -> "
                      << (100 * currentIps) / currentIpsMax << "%" << endl
                      << flush;

                    if (!desktop) link.SetTitle(s.str());
                    if (options.runFor) cout << s.str();
                    if (options.runFor && zodiac) {
                        const auto status = zodiac->Status();
                        cout << "zodiac: at " << status.retired << " instructions, "
                             << status.time.ticks * 1000 / 32768 << " ms of guest time" << endl;
                    }
                }

                if (desktop) { desktop->microphoneChanged(commandContext); desktop->cameraChanged(commandContext); desktop->serialChanged(commandContext); desktop->syncChanged(commandContext); }
                if (desktop) desktop->usbChanged(commandContext);
                if (desktop) desktop->infraredChanged(commandContext);
                if (desktop) desktop->bluetoothChanged(commandContext);
                if (desktop && desktop->poll(commandContext)) break;
                if (!options.runFor && !desktop && cli::Execute(&commandContext)) break;

                // The SDL thread resizes the window and sends the new layout back with the
                // rotation; input uses the old rotation until then.
                // The Revo's window is the device, which doesn't turn.
                if (revo) commandContext.rotation = Rotation::portrait_0;
                const Rotation wanted = revo ? Rotation::portrait_0 : Rotation((int(commandContext.rotation) + guestTurns) % 4);
                if (wanted != rotation) {
                    rotation = wanted;
                    link.RequestRotation(rotation);
                }

                performance.ReportWork(mainLoop.GetTimesliceSizeUsec());
                const auto delay = mainLoop.GetSuggestedDelayUsec(timestampUsec());
                if (delay > 10) link.WaitForInput(delay);
            }
            if (frameTrace) fclose(frameTrace);
        };

        // Events go straight from SDL to the guest thread through the filter.
        link.InstallFilter();
        if (desktop) link.pointerWindow = watchX11Pointer(window);

        exception_ptr guestError;
        thread guest([&] {
#ifdef __linux__
            pthread_setname_np(pthread_self(), "FrondCore");
#endif
            soc->SetHostInputPending(&link.inputPending);
            try {
                guestLoop();
            } catch (...) {
                guestError = current_exception();
            }
            soc->SetHostInputPending(nullptr);
            // A save still writing finishes here, on this thread, before the core stops.
            if (desktop) desktop->finishPendingSave(commandContext);
            link.Finish();
        });

        // The SDL thread: pumps SDL events, draws handed-over frames and serves the guest
        // thread's requests until the guest thread leaves its loop.
        exception_ptr renderError;
        try {
            bool captured = false;
            optional<DisplayChange> displayPending;
            // SDL's event pump runs the filter for desktop events and, on Android, notices
            // pause and resume (which come as semaphores, not events) and checks AAudio.
            // On Android the filter gets touches and window events without a pump, so the
            // pump runs only after a window or app event and every 100 ms. X11 events only
            // come in while SDL pumps, so the desktop pumps every 2 ms (about 1% of a core).
#ifdef __ANDROID__
            constexpr uint64_t pumpUsec = 100000;
#else
            constexpr uint64_t pumpUsec = 2000;
#endif
            uint64_t lastPump = 0;
            while (!link.Finished()) {
                const uint64_t waitUsec = appBackground ? 50000 : pumpUsec;
                const uint64_t sincePump = timestampUsec() - lastPump;
                link.Wait(sincePump >= waitUsec ? 0 : int((waitUsec - sincePump + 999) / 1000));

                bool inBackground = appBackground;
                RenderNotices notices = link.TakeNotices(inBackground);
                if (notices.pump || timestampUsec() - lastPump >= waitUsec) {
                    SDL_PumpEvents();
                    lastPump = timestampUsec();
                    // Anything SDL queued without the filter (none expected) goes over too.
                    link.DrainQueue();
                    notices |= link.TakeNotices(inBackground);
                }
                hostControllers.Service(timestampUsec());
                appBackground = inBackground;
                redraw = redraw || notices.redraw;
                // Back from the background or textures lost: upload the whole newest frame.
                if (notices.foreground || notices.redrawAll) redrawAll = true;
                // A fitted window lays the device out again once per wake, after the resize
                // events so far, and a lost renderer is made again.
                if ((notices.resized && fitted) || notices.lost) rebuild = true;
                if (const auto requested = link.TakeRotation()) rotationPending = requested;
                {
                    lock_guard<mutex> lock(displayMutex);
                    if (displayRequest && displayPending) displayPending->Merge(*displayRequest);
                    else if (displayRequest) displayPending = displayRequest;
                    displayRequest.reset();
                }

                // A display change resizes a window that isn't fitted, like a rotation, and the
                // new renderer below lays the device out with the new controls.
                if (!appBackground && displayPending) {
                    display.Apply(*displayPending);
                    displayPending.reset();
                    if (deviceType == deviceTypeTG50) {
                        controlView = deviceControlView(display.keyboard, display.jog);
                        controlView.gamepad = display.gamepad;
                        controlView.jogLandscape = display.jogLandscape;
                    }
                    if (revo) controlView.keyboard = display.keyboard;
                    controlView.bare = !display.buttons;
                    arrangeForRotation(shownRotation);
                    const bool wasFitted = fitted;
                    fitted = display.fit != WindowFit::none;
                    sdlRenderer.reset();
                    if (fitted != wasFitted) SDL_SetWindowResizable(window, fitted ? SDL_TRUE : SDL_FALSE);
                    if (!fitted)
                        sdlResizeWindow(window, displayConfiguration, scale, frameRotation(shownRotation),
                                        deviceControls(deviceType, controlView), controlView);
                    rebuild = true;
                }

                if (!appBackground && (rotationPending || rebuild)) {
                    if (rotationPending) {
                        shownRotation = *rotationPending;
                        arrangeForRotation(shownRotation);
                        sdlRenderer.reset();
                        // A fitted window keeps its size and lays the rotated device out inside it.
                        if (!fitted)
                            sdlResizeWindow(window, displayConfiguration, scale, frameRotation(shownRotation),
                                        deviceControls(deviceType, controlView), controlView);
                    }
                    if (newRenderer(rotationPending)) {
                        rotationPending.reset();
                        rebuild = false;
                    }
                }
                if (const auto title = link.TakeTitle()) SDL_SetWindowTitle(window, title->c_str());

                const bool capture = sdlEventHandler.WantsCapture();
                if (capture != captured) {
                    SDL_CaptureMouse(capture ? SDL_TRUE : SDL_FALSE);
                    captured = capture;
                }

                drawPending();
                link.RunCall();
            }
        } catch (...) {
            renderError = current_exception();
        }
        link.Stop();
        guest.join();
        SDL_SetEventFilter(nullptr, nullptr);
        microphone.SetDeviceThread({});
        microphone.CloseOnDeviceThread();
        if (hasMicrophone) soc->SetMicrophoneSource(nullptr);
        if (hasCamera) static_cast<SocPXA*>(soc)->SetCameraSource(nullptr);
        soc->SetPcmCapture(string());  // closes a pcm-capture file left open
        infrared.Stop();
        modem.Stop();
        printer.Stop();
        serial.Stop();
        if (const auto* host = usb.Host()) {
            const auto& c = host->GetCounters();
            cout << "usb: " << c.ticks << " ticks, " << c.frames << " frames, " << c.transactions << " transactions, "
                 << c.setupRetries << " SETUP retries" << endl;
        }
        usb.Stop();
        if (sdlEventHandler.InBackground()) audioDriver.Abandon();
        else audioDriver.Pause();
        reportAudioUnderruns();
        if (!options.runFor && !options.desktopSocket) cli::Stop();
        // A candidate card no save adopted holds nothing the folder needs.
        sdCardReset();
        frondSdCandidate::releaseUnused();
        sdCardStore(1).reset();
        frondSdCandidate::releaseUnused(1);

        if (renderError) rethrow_exception(renderError);
        if (guestError) rethrow_exception(guestError);
        // The last frame the guest thread published, as the one-thread loop drew it.
        if (options.framebufferOutput) drawPending();

        if (desktop && desktop->SaveFailed()) return false;

        if (options.framebufferOutput) {
            bool blank = false;
            if (!sdlRenderer->SaveFramebuffer(options.framebufferOutput->c_str(), blank)) {
                cerr << "failed to save framebuffer: " << SDL_GetError() << endl;
                return false;
            }
            if (blank) cout << "framebuffer output with the LCD off, saved a black frame" << endl;
        }

        return true;
    }

}  // namespace

#ifndef __ANDROID__
// --controller-listen: "ready", then each game controller key as it goes down, by its ControllerMap.h
// name, a line each. For the desktop's press-to-assign, which stops it; it ends by itself after 60 s.
static int listenControllers() {
    if (SDL_Init(SDL_INIT_GAMECONTROLLER | SDL_INIT_EVENTS) < 0) {
        cerr << "no game controllers: " << SDL_GetError() << endl;
        return 1;
    }
    cout << "ready" << endl;
    std::map<SDL_JoystickID, PadReading> pads;
    std::map<SDL_JoystickID, PadKeyMask> held;
    const uint32_t end = SDL_GetTicks() + 60000;
    while (!SDL_TICKS_PASSED(SDL_GetTicks(), end)) {
        SDL_Event event;
        if (!SDL_WaitEventTimeout(&event, 500)) continue;
        SDL_JoystickID which = -1;
        switch (event.type) {
            case SDL_CONTROLLERDEVICEADDED: SDL_GameControllerOpen(event.cdevice.which); break;
            case SDL_CONTROLLERDEVICEREMOVED:
                if (auto* controller = SDL_GameControllerFromInstanceID(event.cdevice.which)) SDL_GameControllerClose(controller);
                pads.erase(event.cdevice.which);
                held.erase(event.cdevice.which);
                break;
            case SDL_CONTROLLERBUTTONDOWN:
            case SDL_CONTROLLERBUTTONUP: {
                which = event.cbutton.which;
                auto& pad = pads[which];
                if (event.cbutton.button >= padButtonCount) break;
                const uint32_t bit = uint32_t(1) << event.cbutton.button;
                pad.buttons = event.type == SDL_CONTROLLERBUTTONDOWN ? pad.buttons | bit : pad.buttons & ~bit;
                break;
            }
            case SDL_CONTROLLERAXISMOTION: {
                which = event.caxis.which;
                auto& pad = pads[which];
                const int16_t value = event.caxis.value;
                switch (event.caxis.axis) {
                    case SDL_CONTROLLER_AXIS_LEFTX: pad.leftX = value; break;
                    case SDL_CONTROLLER_AXIS_LEFTY: pad.leftY = value; break;
                    case SDL_CONTROLLER_AXIS_RIGHTX: pad.rightX = value; break;
                    case SDL_CONTROLLER_AXIS_RIGHTY: pad.rightY = value; break;
                    case SDL_CONTROLLER_AXIS_TRIGGERLEFT: pad.leftTrigger = value; break;
                    case SDL_CONTROLLER_AXIS_TRIGGERRIGHT: pad.rightTrigger = value; break;
                    default: break;
                }
                break;
            }
            default: break;
        }
        if (which < 0 || !pads.count(which)) continue;
        const PadKeyMask now = padKeysHeld(pads[which]), pressed = now & ~held[which];
        held[which] = now;
        for (int key = 0; key < int(PadKey::count); ++key)
            if (pressed & padKeyBit(PadKey(key))) cout << padKeyId(PadKey(key)) << endl;
    }
    SDL_Quit();
    return 0;
}
#endif

int main(int argc, char** argv) {
    // A launcher that dies leaves stdout and stderr without a reader; the core still has to save.
#ifdef SIGPIPE
    signal(SIGPIPE, SIG_IGN);
#endif
    // The card tool: make, import or export a card file without starting a machine.
    if (argc >= 2 && std::string(argv[1]) == "--card")
        return frondCardTool::cliMain(std::vector<std::string>(argv + 2, argv + argc));
    // The Zaurus CF builder: an SL-C3000 Microdrive image from a Sharp HDD1 archive.
    if (argc >= 2 && std::string(argv[1]) == "--zaurus-cf")
        return frondZaurusCf::cliMain(std::vector<std::string>(argv + 2, argv + argc));

    argparse::ArgumentParser program("frond-core", "0.21.0");

    program.add_description("Frond handheld emulator");

    program.add_argument("nor_or_session").help("Firmware image or saved session").required();

    program.add_argument("--nand", "-n").help("NAND rom file").metavar("<nand file>");
    program.add_argument("--spitz-prom").help("8 MiB CS0 dump for SL-C3000 PROM boot or sibling font resources").metavar("<prom file>");
    program.add_argument("--zaurus-factory-reset")
        .help("Initialise home and factory disk folders on a cold boot of the SL-C1000, SL-C3100 or SL-C3200")
        .default_value(false).implicit_value(true);
    program.add_argument("--microdrive").help("Zaurus internal Microdrive disk image").metavar("<disk image>");
    program.add_argument("--microdrive-writable").help("Let the Zaurus write to the Microdrive image").default_value(false).implicit_value(true);

    program.add_argument("--cf").help("Raw image for the external Zaurus CF slot").metavar("<disk image>");
    program.add_argument("--cf-protected").help("Write-protect the CF card").default_value(false).implicit_value(true);
    program.add_argument("--mmc").help("Use a legacy MMC for the Zaurus --sd image on cold boot")
        .default_value(false).implicit_value(true);

    program.add_argument("--device")
        .help("device profile name for raw firmware; detected from firmware when omitted")
        .metavar("<name>");

    program.add_argument("--run-for")
        .help("exit after this many wall-clock seconds and print execution diagnostics")
        .scan<'u', unsigned int>();

    program.add_argument("--framebuffer-output")
        .help("save the unrotated LCD framebuffer as PNG at the end of --run-for");

    program.add_argument("--headphones-in")
        .help("start with headphones plugged in on a supported ARM Palm")
        .default_value(false).implicit_value(true);

    program.add_argument("--any-firmware")
        .help("rx1950: take any CEBL.nbf and don't warn about another CEOS.nbf; a new machine's session records it")
        .default_value(false).implicit_value(true);

    program.add_argument("--battery")
        .help("the battery: max, level N or host N (0-100), then charging or battery (not charging); max charging by default")
        .metavar("<\"max|level N|host N [charging|battery]\">")
        .default_value(string("max"))
        .action([](const string& value) {
            BatteryPower parsed;
            if (!BatteryPower::Parse(value, parsed)) throw runtime_error("--battery is max, level N or host N, then charging or battery");
            return value;
        });

    program.add_argument("--engine")
        .help("CPU engine: exact (the interpreter) or fast (the JIT where it's built in, the Zodiac's own Fast path)")
        .metavar("<exact|fast>")
        .action([](const string& value) {
            if (value != "exact" && value != "fast") throw runtime_error("--engine is exact or fast");
            return value;
        });

    program.add_argument("--psion-model")
        .help("Psion Revo Plus model: revo-plus (UK) or mako (the Diamond Mako, US); a saved machine takes it from its next reset")
        .metavar("<revo-plus|mako>")
        .action([](const string& value) {
            if (value != "revo-plus" && value != "mako") throw runtime_error("--psion-model is revo-plus or mako");
            return value;
        });

    program.add_argument("--view-turn")
        .help("what turns a device whose OS turns its screen (the Zodiac): program (upright for the running "
              "program) or window (upright for the window's shape)")
        .metavar("<program|window>")
        .default_value(string("program"))
        .action([](const string& value) {
            if (value != "program" && value != "window") throw runtime_error("--view-turn is program or window");
            return value;
        });

    program.add_argument("--fast-audio", "--experimental-fast-audio")
        .help("preview one qualified stereo stream before the firmware audio queue")
        .default_value(false).implicit_value(true);

    program.add_argument("--low-latency-queue")
        .help("use the low-latency audio queue limits without the preview, on any device")
        .default_value(false).implicit_value(true);

    program.add_argument("--input-replay")
        .help("replay timestamped pen/key events and snapshots from a text file");

    program.add_argument("--emulated-time")
        .help("give every guest second the full --mips, however slow the host, and time input replays in guest time")
        .default_value(false).implicit_value(true);

    program.add_argument("--sd", "-s").help("SD card file").metavar("<SD card file>");

    program.add_argument("--ram-size")
        .help("RAM size in MB (16 or 32)")
        .metavar("<size>")
        .scan<'u', unsigned int>();
    ;

    program.add_argument("--audio-period")
        .help("host audio period in frames (64..8192); default 512")
        .metavar("<frames>")
        .scan<'u', unsigned int>()
        .default_value(512u);

    program.add_argument("--controller-map")
        .help("game controller buttons for the device's buttons, as KEY:BUTTON,... (SDL button names), or none")
        .metavar("<map>");

    program.add_argument("--controller-listen")
        .help("print each game controller button as it is pressed, for 60 s, and exit")
        .default_value(false)
        .implicit_value(true);

    program.add_argument("--no-rumble")
        .help("Zodiac: no rumble on game controllers or in the window")
        .default_value(false)
        .implicit_value(true);

    program.add_argument("--direct-stick")
        .help("Zodiac, Fast engine only: the ROM takes each stick sample as it is, without its filter")
        .default_value(false)
        .implicit_value(true);

    program.add_argument("--no-sound", "-q")
        .help("start with audio off")
        .default_value(false)
        .implicit_value(true);

    program.add_argument("--gdb")
        .help("wait for native ARM/Thumb GDB on 127.0.0.1 (port 1..65535)")
        .metavar("<port>")
        .scan<'u', unsigned int>();

    program.add_argument("--mips")
        .help("fixed core clock in MHz; default: the device's own clock (Original)")
        .metavar("<mhz>")
        .scan<'u', unsigned int>();

    program.add_argument("--speed")
        .help("original (the device's own clock), 1.5x, 2x, 3x, 4x or 8x that clock (Faster), or uncapped")
        .metavar("<speed>");

    program.add_argument("--small-window")
        .help("use a 1x window (alias for --window-scale 1)")
        .default_value(false)
        .implicit_value(true);

    program.add_argument("--window-scale")
        .help("window scale: 1, 1.25, 1.5, 1.75, 2, 2.5, 3, 3.5 or 4; default: largest up to 2 that fits")
        .action([](const string& value) {
            if (value == "1") return 1.f;
            if (value == "1.25") return 1.25f;
            if (value == "1.5") return 1.5f;
            if (value == "1.75") return 1.75f;
            if (value == "2") return 2.f;
            // The desktop doubles its scale for 160-pixel screens.
            if (value == "2.5") return 2.5f;
            if (value == "3") return 3.f;
            if (value == "3.5") return 3.5f;
            if (value == "4") return 4.f;
            throw runtime_error("invalid window scale: " + value);
        });
    program.add_argument("--window-fit")
        .help("fit the device to a resizable window: fit, whole or fill")
        .action([](const string& value) {
            WindowFit fit;
            if (!parseWindowFit(value, fit)) throw runtime_error("invalid window fit: " + value);
            return fit;
        });
    program.add_argument("--window-background")
        .help("colour around a fitted device as RRGGBB; default: 000000")
        .action([](const string& value) {
            uint32_t colour;
            if (!parseWindowColour(value, colour)) throw runtime_error("invalid window background: " + value);
            return colour;
        });
    program.add_argument("--window-hidden")
        .help("start with the window unmapped, for the desktop app to embed; window-show shows it")
        .default_value(false).implicit_value(true);
    program.add_argument("--smooth-lcd")
        .help("smooth LCD scaling instead of sharp nearest-neighbour pixels")
        .default_value(false).implicit_value(true);

    program.add_argument("--hide-keyboard")
        .help("hide the TG50 keyboard")
        .default_value(false).implicit_value(true);
    program.add_argument("--hide-buttons")
        .help("start without the device's button bar art and keys")
        .default_value(false).implicit_value(true);
    program.add_argument("--gamepad")
        .help("CLIÉ game controller on the TG50 at start, on or off, over the session's; default: the session's")
        .action([](const string& value) {
            if (value != "on" && value != "off") throw runtime_error("invalid --gamepad: " + value);
            return value == "on";
        });
    program.add_argument("--hide-jog-controls")
        .help("hide the TG50 jog controls; same as --jog-controls hidden")
        .default_value(false).implicit_value(true);
    program.add_argument("--jog-controls")
        .help("TG50 jog controls: hidden, screen (left of the LCD) or keyboard (left of the keyboard); default: screen")
        .action([](const string& value) {
            JogPlacement placement;
            if (!parseJogPlacement(value, placement)) throw runtime_error("invalid jog controls: " + value);
            return placement;
        });
    program.add_argument("--jog-controls-landscape")
        .help("TG50 jog controls in landscape with the game controller: hidden, beside (left of the left grip), "
              "under or over (the screen, turned on their side); default: beside")
        .action([](const string& value) {
            JogLandscape placement;
            if (!parseJogLandscape(value, placement)) throw runtime_error("invalid landscape jog controls: " + value);
            return placement;
        });

    program.add_argument("--display")
        .help(
            "display mode (if supported); valid are 160x160, 160x240, 240x240, 240x320, "
            "320x320, 320x480, 480x480, 480x720")
        .metavar("<resolution>")
        .action([](const string& value) {
            if (value == "160x160") return DisplayMode::mode_160x160;
            if (value == "160x220") return DisplayMode::mode_160x220;
            if (value == "240x240") return DisplayMode::mode_240x240;
            if (value == "240x320") return DisplayMode::mode_240x320;
            if (value == "320x320") return DisplayMode::mode_320x320;
            if (value == "320x480") return DisplayMode::mode_320x480;
            if (value == "480x480") return DisplayMode::mode_480x480;
            if (value == "480x720") return DisplayMode::mode_480x720;

            throw runtime_error("invalid display mode");
        });

    program.add_argument("--desktop-socket").help("private desktop control socket");

    program.add_argument("--test-palm-wifi")
        .help("enable test-only Palm Wi-Fi Card commands on the desktop socket")
        .default_value(false).implicit_value(true);

    program.add_argument("--save-on-disconnect")
        .help("save the session here if the desktop's control socket goes without a quit")
        .metavar("<session file>");

    program.add_argument("--work-folder")
        .help("run a session from elsewhere in this empty machine folder; its cards are copied there")
        .metavar("<folder>");

    program.add_argument("--card-swap")
        .help("the machine folder's card files may have changed since the save; a changed slot resumes as a hot swap")
        .default_value(false).implicit_value(true);
    program.add_argument("--card-identity")
        .help("with --card-swap, the identity of a card put in, as 64 hex digits")
        .metavar("<hex>");
    program.add_argument("--card-protected")
        .help("with --card-swap, a card put in is write protected")
        .default_value(false).implicit_value(true);

    program.add_argument("--sd2-card-identity")
        .help("with --card-swap, the identity of the card put in the second SD slot, as 64 hex digits")
        .metavar("<hex>");
    program.add_argument("--sd2-card-protected")
        .help("with --sd2-card-identity, the card put in the second SD slot is write protected")
        .default_value(false).implicit_value(true);

    program.add_argument("--serial")
        .help("connect the TX serial port to a host PTY (pty), a TCP listener on 127.0.0.1 "
              "(tcp:PORT), a Unix socket (unix:PATH, in a 0700 folder you own), one client at a time, or the "
              "built-in sync manager (sync), or the core's Hayes modem (modem) on devices with one, or Frond Printer (printer) on the Psion Revo's dock port; default off")
        .metavar("<off|pty|tcp:PORT|unix:PATH|sync|modem|printer>");

    program.add_argument("--bluetooth")
        .help("connect the virtual Bluetooth radio to a local H4 controller Unix socket; default off")
        .metavar("<off|/controller/socket>");

    program.add_argument("--music-hooks")
        .help("Zodiac: catch the games' MIDI music calls and print them on stderr; default off")
        .default_value(false)
        .implicit_value(true);

    program.add_argument("--music-soundfont")
        .help("Zodiac: play the games' MIDI music through this SoundFont 2 file (turns the music hooks on)")
        .metavar("<file.sf2>");

    program.add_argument("--music-midi-out")
        .help("Zodiac: send the games' MIDI music to this MIDI output port: its number or part of its name from "
              "--music-midi-ports, or virtual for a port of Frond's own (turns the music hooks on)")
        .metavar("<port|virtual>");

    program.add_argument("--music-midi-ports")
        .help("list the MIDI output ports and exit")
        .default_value(false)
        .implicit_value(true);

    program.add_argument("--irda")
        .help("connect infrared SIR bytes to a host PTY, loopback TCP listener or Unix socket, phone for the core's mobile phone, printer for its IrDA printer or sync for a PC running the Sync Manager (IR HotSync); exclusive with keyboard; default off")
        .metavar("<off|pty|tcp:PORT|unix:PATH|phone|printer|sync>");

    program.add_argument("--usb")
        .help("connect the TX USB HotSync port to a host PTY (pty) or a TCP listener on 127.0.0.1 "
              "(tcp:PORT, one client at a time) through a built-in USB host; on puts the rx1950's cable in, "
              "its RNDIS link going to the host network; default off")
        .metavar("<off|on|pty|tcp:PORT|unix:PATH|sync>");

    program.add_argument("--zaurus-usb-probe")
        .help("attach a virtual USB host and log standard enumeration on the Zaurus")
        .default_value(false).implicit_value(true);

    program.add_argument("--zaurus-usb-storage-probe")
        .help("read Zaurus Drive capacity and its first sector through the Zaurus USB connection")
        .default_value(false).implicit_value(true);

    program.add_argument("--zaurus-usb-storage-write-check")
        .help("compare, replace and read back one sector through Zaurus Drive on disposable media")
        .metavar("<LBA> <expected sector> <replacement sector>").nargs(3);

    program.add_argument("--zaurus-pc-link-files")
        .help("forward a local TCP port to the Sharp PC Link file server over USB")
        .metavar("<port>").scan<'u', unsigned>();

    program.add_argument("--zaurus-usb-network-probe")
        .help("attach a virtual desktop to the Zaurus stock PC Link USB TCP/IP mode")
        .default_value(false).implicit_value(true);

    program.add_argument("--sync-network").help("route Network HotSync to the built-in sync manager").default_value(false).implicit_value(true);
    program.add_argument("--sync-folder")
        .help("the sync manager's folder of profiles and backups; default the user's data folder")
        .metavar("<folder>");
    program.add_argument("--sync-profile").help("sync with this profile instead of the handheld's assigned one").metavar("<name>");
    program.add_argument("--sync-machine").help("this machine's key in the sync manager, to remember its profile").metavar("<key>");
    program.add_argument("--sync-user").help("the user name a new handheld gets on its first HotSync").metavar("<name>");

    program.add_argument("--script").help("execute script on startup").metavar("<script file>");

#ifndef __ANDROID__
    // Before parsing, which wants a session.
    for (int i = 1; i < argc; ++i) {
        if (std::string(argv[i]) != "--music-midi-ports") continue;
        std::vector<std::string> ports;
        std::string error;
        if (!zodiacMidiPorts(ports, error)) {
            cerr << "no MIDI: " << error << endl;
            return 1;
        }
        if (ports.empty()) cout << "no MIDI output ports" << endl;
        for (size_t p = 0; p < ports.size(); ++p) cout << p << ": " << ports[p] << endl;
        return 0;
    }
    for (int i = 1; i < argc; ++i)
        if (std::string(argv[i]) == "--controller-listen") return listenControllers();
#endif

    try {
        program.parse_args(argc, argv);
    } catch (const invalid_argument& e) {
        cerr << "invalid argument" << endl << endl;
        cerr << program;

        exit(1);
    } catch (const runtime_error& e) {
        cerr << e.what() << endl << endl;
        cerr << program;

        exit(1);
    }

    Options options = {.norOrSession = program.get("nor_or_session"),
                       .nand = program.present("--nand"),
                       .sd = program.present("--sd"),
                       .gdbPort = program.present<unsigned int>("--gdb"),
                       .mips = program.present<unsigned int>("--mips"),
                       .speed = program.present("--speed"),
                       .disableAudio = program.get<bool>("--no-sound"),
                       .audioPeriod = program.get<unsigned int>("--audio-period"),
                       .script = program.present("--script"),
                       .ramSize = program.present<unsigned int>("--ram-size"),
                       .smallWindow = program.get<bool>("--small-window"),
                       .windowScale = program.present<float>("--window-scale"),
                       .smoothLcd = program.get<bool>("--smooth-lcd"),
                       .hideKeyboard = program.get<bool>("--hide-keyboard"),
                       .hideButtons = program.get<bool>("--hide-buttons"),
                       .gamepad = program.present<bool>("--gamepad"),
                       .hideJogControls = program.get<bool>("--hide-jog-controls"),
                       .jogPlacement = program.present<JogPlacement>("--jog-controls"),
                       .jogLandscape = program.present<JogLandscape>("--jog-controls-landscape"),
                       .windowFit = program.present<WindowFit>("--window-fit").value_or(WindowFit::none),
                       .windowHidden = program.get<bool>("--window-hidden"),
                       .windowBackground = program.present<uint32_t>("--window-background").value_or(0),
                       .displayMode = program.present<DisplayMode>("--display"),
                       .device = program.present("--device"),
                       .experimentalFastAudio = program.get<bool>("--fast-audio"),
                       .lowLatencyQueue = program.get<bool>("--low-latency-queue"),
                       .runFor = program.present<unsigned int>("--run-for"),
                       .framebufferOutput = program.present("--framebuffer-output"),
                       .inputReplay = program.present("--input-replay"),
                       .emulatedTime = program.get<bool>("--emulated-time"),
                       .desktopSocket = program.present("--desktop-socket"),
                       .testPalmWifi = program.get<bool>("--test-palm-wifi"),
                       .saveOnDisconnect = program.present("--save-on-disconnect"),
                       .workFolder = program.present("--work-folder"),
                       .serial = program.present("--serial"),
                       .infrared = program.present("--irda"),
                       .usb = program.present("--usb"),
                       .zaurusUsbProbe = program.get<bool>("--zaurus-usb-probe"),
                       .zaurusUsbStorageProbe = program.get<bool>("--zaurus-usb-storage-probe"),
                       .zaurusUsbNetworkProbe = program.get<bool>("--zaurus-usb-network-probe"),
                       .zaurusUsbWriteCheck = program.present<vector<string>>("--zaurus-usb-storage-write-check"),
                       .zaurusPcLinkFiles = program.present<unsigned>("--zaurus-pc-link-files"),
                       .syncNetwork = program.get<bool>("--sync-network"),
                       .syncFolder = program.present("--sync-folder"),
                       .syncProfile = program.present("--sync-profile"),
                       .syncMachine = program.present("--sync-machine"),
                       .syncUser = program.present("--sync-user"),
                       .bluetooth = program.present("--bluetooth"),
                       .musicHooks = program.get<bool>("--music-hooks"),
                       .musicSoundFont = program.present("--music-soundfont"),
                       .musicMidiOut = program.present("--music-midi-out"),
                       .cardSwap = program.get<bool>("--card-swap"),
                       .cardIdentity = program.present("--card-identity"),
                       .cardProtected = program.get<bool>("--card-protected"),
                       .sd2CardIdentity = program.present("--sd2-card-identity"),
                       .sd2CardProtected = program.get<bool>("--sd2-card-protected"),
                       .engine = program.present("--engine"),
                       .psionModel = program.present("--psion-model"),
                       .spitzProm = program.present("--spitz-prom"),
                       .microdrive = program.present("--microdrive"),
                       .microdriveWritable = program.get<bool>("--microdrive-writable"),
                       .compactFlash = program.present("--cf"),
                       .compactFlashProtected = program.get<bool>("--cf-protected"),
                       .spitzMmc = program.get<bool>("--mmc"),
                       .spitzFactoryReset = program.get<bool>("--zaurus-factory-reset"),
                       .viewFollowsWindow = program.get("--view-turn") == "window",
                       .disableRumble = program.get<bool>("--no-rumble"),
                       .directStick = program.get<bool>("--direct-stick"),
                       .controllerMap = program.present("--controller-map"),
                       .headphonesIn = program.get<bool>("--headphones-in"),
                       .anyFirmware = program.get<bool>("--any-firmware")};
    BatteryPower::Parse(program.get("--battery"), options.battery);

    logEnable();

    try {
        if (!run(options)) return 1;
    } catch (const std::exception& error) {
        cerr << error.what() << endl;
        return 1;
    }

    return 0;
}
