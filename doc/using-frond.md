# Using Frond

How to run machines in Frond on Linux and Android. This guide covers both and says where they differ. The 68k Palms (see the Devices table in the [README](../README.md)) have their own notes under Settings, Buttons and Connections. Install and firmware sizes are in the [README](../README.md). For command line options, console commands and the control socket see [developer-reference.md](developer-reference.md), for tests [testing.md](testing.md) and for speed and audio diagnostics [performance.md](performance.md).

## Firmware and machines

Each device you run is a machine on the Devices list (Home on Android). For devices with a recognisable NOR image, Frond can pick the model for you. Frond never changes your original firmware.

- **Firmware…** (File menu on Linux, the menu on Android) imports a NOR image and, where the device has one, a NAND image. **Add device** does the same and then starts a new machine. Device can detect the model from the NOR image, or you can choose it. The 68k Palms take one ROM file each (see Firmware in the [README](../README.md)), shown as ROM image, and no NAND. The Zodiac also takes Tapwave's Zodiac 1.1 update, the zip or the PRC in it, as its NOR image. Frond makes the ROM from it and stops if it isn't that update. The HP iPAQ rx1950 takes `CEBL.nbf` from HP's Windows Mobile 5 ROM 1.01.00 ENG as its NOR image and `CEOS.nbf` from the same ROM as its OS image. Another OS `.nbf`, like a custom ROM, works as the OS image too, with a warning that it isn't the tested one; a file that isn't an `.nbf` is refused. A NOR image that belongs to another device than the one chosen is refused. The images are copied into `~/.local/share/frond/firmware/<device>/` on Linux, so you can move the originals.
- The first start runs the device's own setup. On Palm OS, if taps land in the wrong place, calibrate the screen in Prefs. The rx1950 starts with Windows Mobile's screen alignment, then its setup.
- **Edit settings…** changes a machine's display and sound settings while it's stopped. Cancel keeps the old ones. Two machines of the same model can have different settings.
- **Rename…**, **Duplicate**, **Export…** and **Delete** are in the row's menu (right-click or the … button on Linux). **Import session…** in the File menu (Import session in the Android menu) brings an exported machine back. A row shows the device, when it was saved and its size. "Saved by an older Frond" rows can only be deleted.
- **Hard reset** erases everything on the device. **Save first** in its prompt saves the machine before erasing. The T|X, E2, E3, Palm Z22, TG50, the 68k Palms and Dana then ask whether to erase all data, press up to erase. The Zire 31 erases at once and starts at Welcome. The Zire 72 erases at once and starts at calibration. The rx1950 erases its storage (your files, programs and settings) and starts at Windows Mobile's first screen.
- **Reset…** (a soft reset) is in the Machine menu on Linux and the ⋮ menu on Android.

On Linux each machine is a folder, `~/.local/share/frond/sessions/<name>/`, with the session (`<name>.frond`), its settings (`<name>.frond.settings.json`), a lock file, the card files (`sd.frondsd`, `ms.frondms` or `ms.frondmsp`) and, on a device with NAND, its internal NAND (`nand.frondnand`). A machine that was never saved has a `<name>.frond.new` marker instead of the session. Export writes the same folder with the NAND packed as `nand.frondnand.gz`, so keep the settings with it when you move it. A T|X exports at about 43 MB though its folder is about 160 MB, and an E2 at about 9 MB against 40 MB. Android exports the folder as a zip, and both apps import either. Android keeps the same folders in the app's storage. A machine is locked while it's open, so two windows can't overwrite it.

The 6 MiB E2 de-NVFS image is imported as Tungsten E2, with 32 MiB RAM by default and no NAND file needed. Its databases live in RAM, so save the session to keep them. The NOR must have the rePalm/Dmitry.GR card header at 0x20000, with the card running to the end of the image. Power and automatic sleep are disabled for this firmware; it stays awake while running.

The Tungsten E3 uses the modified 8 MiB ROM on the E2 board, with 32 MiB RAM by default. NAND is optional. Its saved device name stays `palm-e2-franken`. The 320×480 screen includes Palm OS's input area and status bar, with no extra silkscreen below it. Home and Menu use the status bar whether the input area is open or closed. Frond keeps sleep disabled for this ROM, so the E3 has no Power control. The ROM has no Bluetooth stack, and its network library needs one, so the E3 has no Bluetooth, mobile phone or dial-up; those rows are greyed out.

The Palm Z22 takes one raw NAND dump with spare bytes. Choose it in Import firmware. Follow Palm OS setup if it opens. If you land in Date & Time, tap Done and then Home. The Display icon beside Graffiti has Low and High brightness and a contrast slider. For USB or infrared HotSync with Sync Manager, choose Sync Manager on that connection, then start the sync in the Palm HotSync app. The speaker plays alarms, system sounds and game tones. Stock Palm OS on this model leaves sampled audio playback unavailable.

Which ROM each 68k device and the Zodiac take:

- The Palm III takes its OS 3.0, 3.3 or 4.1 ROM (2, 1.3 and 1.7 MB, retail or debug). Pick 3.0 for the OS it shipped with, 3.3 for the last 3.x one and 4.1 for the newest, which boots like the IIIx 4.1. 3.3 and 4.1 have the setup pages, 3.0 goes straight to Preferences. The IIIx and the rest take no Palm III ROM.
- The IIIx takes the OS 3.1 ROM (retail or debug), a generic OS 3.5 EZ ROM (retail or debug), or the IIIx/V OS 4.1 ROM. For a IIIe, select Palm IIIe when importing the IIIx retail OS 3.1 ROM (1,212,416 bytes).
- The IIIxe takes its OS 3.5 ROM (1,605,632 bytes), the V the OS 3.1, 3.3 or 4.1 ROMs, the Vx the OS 3.3 or 4.1 ROM (2 MiB), and the IIIc its OS 4.1 ROM (1,736,704 bytes).
- The m100 and m105 take the OS 3.5.1 ROM (2 MiB). Frond offers the m100 when it sees one, so choose the m105 yourself.
- The m125 takes its OS 4.0.1 ROM (3 MiB), the m130 its OS 4.0 ROM (4 MiB), the m500 its OS 4.1 ROM (2,424,832 bytes) and the c500 the WorkPad ROM (2,621,440 bytes) or the m500's, so choose the c500 yourself.
- The m505, m515 and m520 take their own OS 4.1 ROMs (4 MiB), and none of these four takes another's.
- The CLIÉ T415 takes the retail T415 ROM, including the 8 MiB dump with two identical copies of its 4 MiB flash. The Sony T400 ROM from POSE also works.
- Both Danas use the same ROM, so choose AlphaSmart Dana Wireless when you add one, as the ROM itself says Dana.
- Zodiac 1 (32 MiB) and Zodiac 2 (128 MiB) use the same 1.1 ROM. Choose **Tapwave Zodiac 1** when adding that model. Automatic detection picks the Zodiac 2. For either model, pick Tapwave's `Zodiac_1.1_ROM_Update.zip` (or the `.prc` in it) as the NOR image and Frond takes the ROM out of it. `tools/zodiac-rom.py UPDATE OUT.rom` does the same on its own.
- The Psion Revo and Revo Plus take an 8 MiB EPOC ROM file and the 618c a 16 MiB one. Frond picks the Revo for an 8 MiB ROM, so choose Psion Revo Plus yourself for that one. A ROM for another Psion is refused with the name of the right device.

A session has your firmware, installed apps and personal data in it. Keep it to yourself.

### Sharp Zaurus SL-C3000

Choose **Add device → Sharp Zaurus SL-C3000**. Pick an SL-C3000 `SYSTC300.DBK` backup or raw NAND dump with spare bytes, and supply the internal disk. Frond keeps its own copies of these images.

- On desktop, choose **Use an existing CF image** for a raw disk image. To build an image, choose **Create a CF image**, pick the matching Sharp HDD1 archive and set **Capacity** from 4 to 32 GB. The archive needs its embedded factory seed. The image is sparse and takes more host space as sectors are written.
- On Android, choose **Create from HDD1 archive** and pick the archive, or **Import a CF image** and pick an **Existing CF image**, like one made by the desktop builder or `frond --zaurus-cf`.
- **CS0 boot PROM** is optional. With an existing CF image, supplying a CS0 dump boots through it. For a new desktop CF image, the builder can use CS0 to fill the stock LC Fonts and the machine boots straight into the kernel. Direct boot needs the LC Fonts on the disk.

New machines start on **Exact**. Choose **Fast** to use the JIT. On the first boot, follow Qtopia’s touchscreen, date and owner setup. A fresh start can take several minutes. Sharp 1.01 NAND backups from Conics, TRIsoft and an original SL-C3000 have reached setup. A reconstructed Sharp 1.11 image has reached touchscreen setup in Exact. The TRIsoft English backup can be restored through Qtopia’s **Backup/Restore** from `Backup_Files` at the root of a partitioned FAT16 SD image. An OpenZaurus kernel also needs its matching root filesystem.

#### SL-C1000, SL-C3100 and SL-C3200

Choose the model under **Add device → Sharp**, then pick its Sharp DBK or a raw NAND image with spare bytes. The SL-C1000 needs only the NAND. For the SL-C3100 and SL-C3200, supply a raw internal CF image or choose **Create a CF image** and give Frond the model's Sharp HDD1 archive or TRIsoft SYSPART ZIP. The stock sizes are 4 GB and 6 GB respectively.

An 8 MiB CS0 dump provides the original LC Fonts. Without it, Qtopia can use its other fonts. Characters that require LC Fonts show as replacement glyphs. The three models start on **Exact** in the desktop and Android apps. **Fast** is also available.

To copy files with the SL-C1000, mount an SD or external CF card in Qtopia and open **PC Link…** under Storage on Linux or macOS, or under **More** on Android. Choose the card's folder. The SL-C3100 and SL-C3200 use **Internal Disk** in PC Link, as the SL-C3000 does.

For an SL-C3100 with no NAND backup, extract Sharp's 1.02 card updater with an archive tool. Use its `zImage.bin`, `initrd.bin` and `mversion.bin` to make NAND and its `hdimage1.tgz` to make the internal disk. Use working copies. The first boot initialises the home partition and the factory disk folders.

```sh
python3 tools/create-zaurus-nand.py --updater-dir sharp-update --output c3100.nand
mkdir c3100
out/frond --zaurus-cf --device sharp-zaurus-sl-c3100 --hdd1 sharp-update/hdimage1.tgz --output c3100/microdrive.img
out/frond c3100.nand --device sharp-zaurus-sl-c3100 --work-folder c3100 --microdrive c3100/microdrive.img \
    --microdrive-writable --zaurus-factory-reset
```

After setup, enter `save-session c3100/c3100.frond` at the core prompt. Reopen that file or import the complete `c3100` folder.

#### Controls

Use **Display → Lid** on desktop or **More → Settings → Display** on Android. Open shows the clamshell keyboard. Folded portrait shows the side roller, OK and Cancel. The bezel icons work by touch. **Battery door locked** is under Display on desktop and the Battery tab on Android.

Type with the host keyboard or tap the drawn keys. Alt is Fn, and F1 through F4 are Calendar, Address Book, Mail and Menu. F6 is Home. F10 is Power. In the stand-alone core and on Android with a hardware keyboard, F11 opens or closes the lid and F12 toggles the fold. On desktop, F11 is full screen and F12 is Screenshot.

Under Audio, plug in headphones or the **CE-RH2 remote**. The remote’s buttons appear when it is attached. Enable **Microphone** while running to let guest apps record. Reset and reopening disarm the microphone. **Low-latency audio** uses a shorter playback queue. Early Audio is unavailable on this model.

#### Storage and connections

- The internal CF, external CF and SD/MMC slot are separate. The SL-C1000 has no internal CF. Unmount a removable card in Qtopia before ejecting it from Storage. Change the SD or MMC card type with the slot empty. **Files…** edits FAT12 or FAT16 on an ejected card. You can export other filesystems as raw images.
- To install an IPK, eject a writable card, queue the file under **Applications** and reinsert the card. Open **Add/Remove Software** in Qtopia to install it.
- Save and stop before you duplicate or export a machine. A copy includes its private internal CF and removable cards. After an interrupted save, open the original machine and save it again before exporting. **Save a copy…** while running and **Hard reset** are unavailable.
- In Storage, use the external CF slot for a **Billionton BIL-10BT Ethernet** or **D-Link DCF-660W Wi-Fi** card. Eject it before inserting an external CF disk. Use Qtopia’s Network settings for the corresponding LAN or wireless connection.
- Under Infrared in **Connections**, choose a connection for beaming or **Mobile phone** for dial-up. On the Zaurus, use Qtopia’s **IrDA – PPP** service to dial.
- In Storage, **USB flash drive → Insert image…** plugs in a read-only raw USB disk. Eject it to use the Zaurus’s USB device cable. USB keyboards and mice are unavailable.
- Open **Connections → USB** on desktop or **More → Connections → USB cable** on Android. Choose **Zaurus Drive (probe)** to check media and read the first sector of the volume selected in Qtopia. The probe logs the result in the emulator log. **PC Link cable** (**PC Link (TCP/IP)** on Android) connects the stock USB TCP/IP link for testing. Select **Off** to disconnect before opening the file browser.
- To copy files through PC Link, set **PC Link → USB (TCP/IP)** in Qtopia. Open **Storage → Internal CF → PC Link…** on Linux or macOS, or **More → PC Link…** on Android. Use the file pickers to copy to or from the Internal Disk. A send refuses an existing filename. Close the browser to disconnect. On Android in Fast, audio pauses until you close it. The Windows file browser and Intellisync data sync are unavailable.

For a command line boot from stock NAND and a raw internal CF image, run the core (`out/frond` from a source build or `/usr/lib/frond/frond-core` in the Debian package).

```sh
out/frond SYSTC300.DBK --device sharp-zaurus-sl-c3000 --microdrive microdrive.img
```

Add `--spitz-prom cs0.bin` to boot through a CS0 dump. The core opens the internal image read-only by default. Pass `--microdrive-writable` with a working copy to keep disk writes. Use `--cf` for a raw image in the external CF slot and `--mmc` with `--sd` for a legacy MMC image. See the [developer reference](developer-reference.md#sl-c3000) for USB probes and command line options.

## Running a machine

On Linux the window shows the running machine's controls instead of the list, and the title is its name. Double-click a row, press Enter or click **Start** to start it.

- **Save** (Ctrl+S) saves the machine. **Save a copy…** writes a separate snapshot and leaves the machine as it is.
- **Save and Stop** saves and goes back to the list. Closing the window saves too, and the next launch resumes the last machine if **Resume last session on startup** is on (File → Settings…). On Android, leaving the machine saves it.
- If saving fails Frond stays open and offers Retry, Cancel or Discard. There is no autosave, so a crash or power loss loses everything since the last save.
- **Emulator log** shows the core's messages. On Android it has a Copy button.
- **Force Stop…** shows up if the emulator stops answering (Linux only). It stops without saving.
- **Rotate** turns the view, and the button bar stays under the screen.

### Android bar, menu and sheets

On Android the controls sit in a bar along the top of the running machine. Taps outside it go to the device, and the machine keeps running while a menu or sheet is open.

- The bar has back (saves and leaves), the machine's name and engine, then Applications, Storage, Sound, Power and the ⋮ menu. Storage shows the card's state (in, out, ejected or none) on devices with a slot. Power only appears where the device has a power key. The keyboard button shows when the infrared keyboard is attached.
- ⋮ lists Hold (TG50), Infrared keyboard, Microphone and Network with their state, then Display…, Connections… and Screenshot, then Hide bar, Save a copy… and Emulator log, then Reset and Hard reset…. On the 68k Palms and Dana rows the device doesn't have are left out, on the others they're greyed out. Screenshot saves a PNG of the Palm to Pictures/Frond.
- Applications, Storage, Display and Connections open as a sheet over the bottom of the screen, or at the side in landscape, so the screen stays in view. Tap outside it or press back to close it. Files… opens full screen.
- Display has the display settings, Rotate and Audio. Connections has infrared, Bluetooth, serial, USB HotSync, the Dana's USB port and Wi-Fi, the debugger and HotSync.
- Hide bar leaves a small handle at the top edge. Tap it or swipe down on it to bring the bar back. Whether the bar shows is remembered for each machine. In landscape the bar is shorter.
- Top bar (in Edit settings and the Display sheet) is Auto-hide or Own space. Auto-hide puts the bar over the screen and hides it after a few seconds without a touch. Own space moves the screen down to leave room for it, in portrait and landscape. With little room left, the bar goes over the Palm instead.

### Linux bar and panels

On Linux the bar sits at the top of Frond's window while a machine runs, above a Machine menu with the same rows as ⋮ on Android plus Full screen, Save and Save and Stop (Hard reset… is red). The device is inside Frond's window under the bar (on X11, and on Wayland through XWayland). Applications, Storage, Display and Connections open as a panel at the right of the Palm and the window grows to the right, so the Palm keeps its size. Hide bar leaves a thin strip with a tab at the top, and the choice is remembered for each machine. The Machine menu shows each row's keys. Display has Size, Smooth pixels, Show keyboard and Jog controls (TG50) and Speed, which change while the device runs. Rumble or Vibrate is there too where the device has it, and changes while the device runs. Model (Revo Plus) and Low-latency audio are there as well and apply at the next start. A click on the device gives it the keys and a click in a panel takes them back, wherever the pointer is when you type; switching to another window and back keeps the choice. If the device's window can't be embedded, it stays in its own window, with the bar and the panels in Frond's window. Ctrl+1 to Ctrl+4 open and close them, and so does the bar button or the panel's ✕.

F11 or the Full screen row in the Machine menu fills the screen. The bar hides after 3 seconds and comes back when the pointer touches the top edge. Panels open over the device instead of widening the window.

Shortcuts work in the device window and in Frond's: Ctrl+S Save, Ctrl+Shift+S Save a copy, Ctrl+W Save and Stop, Ctrl+I Install, Ctrl+M Sound, Ctrl+B Hide bar, Ctrl+L Emulator log, Ctrl+R Reset, F12 Screenshot, Ctrl+Q Quit. With the infrared keyboard attached, and on a Dana while it has the keys, the Ctrl keys go to the device and only F11 and F12 still come back to Frond.

- Applications lists the installed apps, each with Launch, Export and Delete. Double-click launches. Dropping PRC and PDB files on the window installs them.
- Storage has the card controls below. Display also has Contrast (the grey 68k Palms and Dana), Sound, Microphone and Rotate (not on the 68k Palms, Dana and Revo, which leave out the rows they don't have). Connections has infrared beaming, Bluetooth, serial, USB HotSync, the Dana's USB port and Wi-Fi, HotSync and Pair with another Frond…, which opens Connections.

### Apps

Under Applications (the Linux panel or the Android sheet):

- **Install…** takes PRC and PDB files (several on Linux and Android), once Palm OS has started. As after a HotSync, an app installed while the launcher shows appears in it at once, and the app in front stays.
- **Launch** and **Export** on an app's row start it or write its database as a ZIP. **Delete** asks first, then removes the app and the databases with its creator. Palm OS refuses the app that is open or one in ROM, and leaves its data.
- **Other…** takes any database name, to launch or export it. Use it for an open system database, like `Shim Logs`, that stops the full export.
- **Export all…** writes a ZIP of everything in RAM, other apps and your data included.

Close Palm dialogs first if an install or export can't get through.

On the rx1950 **Install…** copies files to the top folder of the SD card. With one CAB selected, Windows Mobile opens its installer when the card goes back in. Accept the publisher prompt on the emulated screen and finish the install there. If the installer does not open, or you picked several files, open Storage Card in File Explorer and tap the CAB. In Applications, **Refresh** reads the installed programs over ActiveSync. Use Files under Storage to copy files off the card.

### FrondBench

FrondBench times four tests on a Palm OS device and shows the numbers, so Frond's speed can be checked against real devices. On the desktop, Help > FrondBench has **Install on This Device**, which puts it on the running device like any other app, and **Save FrondBench.prc…**, which writes the file for a real Palm. On Android, Install on This Device and Save FrondBench.prc… are at the bottom of the Applications sheet while a machine runs, and Save is also in About. The results go to a Memo (Memos on the T|X, T5, LifeDrive and Treo), so a HotSync brings them to your computer.

On a real device:

1. Install FrondBench.prc with HotSync, by beaming it or from a card, like any other app.
2. Open FrondBench and tap Run. Leave the device alone until it's done. Don't run it from a card on a device that is also syncing or beaming.
3. The results are on screen and in a new Memo. A HotSync brings the Memo to your computer.

To report, open a Real device benchmark issue on GitHub and paste the Memo text. Without HotSync, type in the device, the OS version, how it was run (stock, overclocked, with hacks like UDMH) and the four numbers from the screen.

## Settings

<img src="images/desktop-edit-settings.png" width="200" alt="Edit settings with the Speed list open">

Set these when you add a machine, or in Edit settings while it's stopped. On Android most are in the Display sheet while it runs too.

| Setting | What it does |
|---|---|
| Size (Linux) | 1× to 2× in quarter steps. It starts at the largest that fits the screen. |
| Size (Android) | Fit, Whole steps or Fill. |
| Top bar (Android) | Auto-hide or Own space. See above. |
| Smooth pixels | Softens the LCD. Pixels are sharp by default. |
| Show speed | Not on the 68k Palms and Dana. Shows the clock in MHz the emulated device is running at (the Zodiac shows million instructions a second), in a small box at the bottom right of the screen, updated every second. Where the device can't be embedded in the window (Wayland, Windows, macOS) it follows the engine under the machine name instead, like "Fast · 312 MHz". Off by default. It is in the Display panel too and is saved with the machine. |
| Show keyboard | TG50 and the Revos. On the Revo it draws the keyboard under the screen. |
| Jog controls, Jog in landscape | TG50 only. Jog controls are Hidden, Left of screen or Left of keyboard; with the game controller in, Left of keyboard puts them left of the controller. Jog in landscape is where they go once the game controller's grips are either side of the screen: Hidden, Left of controller, Under screen or Over screen. Under and over turn them on their side, with jog up on the left. |
| Sound | Turns Palm sound on or off. It can also be switched in the Display panel or the bar. |
| Low-latency audio | Less delay between a tap and the sound. See below. |
| Music output | Zodiac only. Where the games' music goes. See [Music output](#music-output). |
| Contrast | The grey 68k Palms and Dana only. 0 to 100, default 50, lower fades the ink and higher darkens the panel. It's in the Display panel too and is saved with the machine. |
| Battery | Maximum (the default, with Charging off), Set level (a 0 to 100 slider) or Host battery, which follows this computer's level and charging, read about once a minute (a computer with no battery reads 100% on external power). Charging says whether the device sits on its charger, for Maximum and Set level. Low levels bring up the device's own warnings and auto-off. It applies at once, is in the Display panel too, and is saved with the machine, not the session. Greyed in the Display panel on devices that don't have it yet, and Charging is greyed there where the charger isn't modelled (the saved choice is kept). |
| Speed | Original, 1.5×, 2×, 3×, 4×, 8× or Uncapped (the 68k Palms stop at 4×); the multiples run that many times faster than Original. On the 68k Palms and Dana, Original runs at the real clock (16.58 MHz on the Palm III, IIIx, IIIe, IIIxe, V, m100 and m105, 20.25 MHz on the Vx and IIIc, 33.16 MHz on the m125, m130, m500, c500, m505, m515 and m520) and Uncapped lets the host run it as fast as it can (timers stay real time); it's in the Display panel or sheet too and applies at once. On the other devices Original follows the clock the Palm OS sets (312 MHz turbo on the T|X and Zire 72, about 199 MHz on the E2, E3, Zire 31 and TG50, 200 MHz on the Z22, lower when the OS slows the chip down) and Uncapped passes `--mips 3000`; both apply at the next start. |
| Engine | Exact or Fast. See [performance.md](performance.md). The 68k Palms and Dana only have Exact, so it never shows there. |

Android also has Settings in the home menu: Orientation (follow the phone, portrait or landscape), the gdb server and its port, and the controller keys.

The button bars and silkscreens are drawn at the chosen size. The E3 uses the E2 button bar, with its input area drawn by Palm OS.

### Music output

Zodiac only. Zodiac games play their music as MIDI, which the Zodiac's own FM chip plays. Music output picks what plays it instead:

- **Built-in FM Synth**: the FM chip, as on a real Zodiac. This is the default.
- **SoundFont**: a SoundFont (`.sf2`) file you pick plays the music. Frond doesn't come with one, so use any General MIDI SoundFont you have. On Linux, click **Choose…** and pick the file; Frond reads it from where it is. On Android, tap the SoundFont row and pick the file; Frond copies it into the app, so you can delete the original.
- **MIDI device**: the music goes to a MIDI device, like a hardware synthesizer or a synth app. On Linux, pick a port from the list, which shows what ALSA has, or Frond's own port, which other programs can connect to. On Android, pick a USB MIDI device or a Bluetooth MIDI device that's already paired; plug it in before opening Edit settings so it's in the list.

With SoundFont or MIDI device, the FM chip is left out of the sound, and sound effects still play as before. The MIDI is held back by the same delay as the sound, so the music lines up with the effects. If the SoundFont can't be read or the MIDI device isn't there when the machine starts, the game's own sound plays. Music output applies at the next start and is saved with the machine.

Anything else the FM chip plays outside the games' MIDI music isn't heard with SoundFont or MIDI device.

### Low-latency audio

Off by default. On the T|X, E2, E3 and Zire 72 with their qualified firmware, it plays one open 44.1 kHz stereo stream with less delay, for music apps like SunVox, and goes back to normal audio when your computer or phone can't keep up, which can pause the sound for a moment. Anything else, like several streams or other formats, uses normal audio.

On the Zire 31, TG50 and rx1950, and on a T|X, E2, E3 or Zire 72 with other firmware, it keeps a shorter audio queue while sound is playing, about 35 ms less delay. Set it before starting the machine. Diagnostics are in [performance.md](performance.md).

## Buttons, keys and controllers

Click or tap the buttons under the screen and the silkscreen areas. Click and hold to hold a button, and chords of different buttons work. Holds are released when the window loses focus.

Keys, with the infrared keyboard detached (attached, they go to the Palm's keyboard driver instead, see [Infrared keyboard](#infrared-keyboard)):

| Key | T\|X | E2 / E3 | Zire 72 | TG50 | Zodiac | 68k Palms |
|---|---|---|---|---|---|---|
| Arrows, Enter | five-way, select | five-way, select | five-way, select | scroll rocker | pushes the stick, Enter presses its centre | scroll rocker (up and down) |
| F1 | Home | Calendar | Calendar | Date Book | Action 1 (bottom) | Date Book |
| F2 | Calendar | Contacts | Contacts | Address | Action 2 (right) | Address |
| F3 | Contacts | Tasks | Music | To Do | Action 3 (left) | To Do List |
| F4 | Web | Note Pad | Camera | Memo Pad | Action 4 (top) | Memo Pad |
| F5 | | | Voice button (hold to record) | Voice button | | |
| F6 | | | | Home | Home | |
| F7 | | | | | Function | |
| F8, F9 | | | | | Left and right triggers | |
| F10 | | | | | Stick centre | |
| Escape | Power | E2: Power | Power | Power | | Power |

On the Zire 31 and Palm Z22, F1 is Calendar, F2 is Contacts, the arrows and Enter work the five-way and Escape is Power.

On the Zodiac, F1 to F4 are the Action buttons and Enter and F10 press the stick's centre. On the TG50 type with the computer keyboard, left Alt is Blue and right Alt is Red. Its jog wheel, jog press and Back are on the side tab. Help → Hardware Keyboard Controls lists the same keys.

**Game controller** (TG50, in the Machine menu on Linux and the corner menu on Android) plugs Sony's CLIÉ game controller into the connector or takes it out while the machine runs. It's drawn in place of the keyboard, and after Rotate its grips sit either side of the upright screen. The TG50's own driver runs it. It's saved for each machine; a session loaded later brings its own state. It's greyed while serial, infrared or USB has the connector. While it's in, the arrows are its arrows, Z and X are A and B, A and S are X and Y, Q is Home, W is Menu and H moves the Hold slide, and these keys no longer type. A game controller works it too: the d-pad or left stick, A, B, X and Y, Start for Home, Back for Menu and the right shoulder button for Hold. On Android, a game controller's d-pad, A, B, X, Y, Start (Home), Select (Menu) and R3 (Hold) press the CLIÉ controller's buttons while it's in, and the CLIÉ's own Home and Menu while it's out, and Settings → Controller → Set controls lists them for a TG50 machine.

The 68k Palms have the four app buttons, the scroll rocker and power under the screen, and the Applications, Menu, Calculator, Find and Graffiti areas on the silkscreen, each drawn after its own device. The m520's screen is 320×320. Typed text from the computer keyboard goes into the Palm. Hold power for about two seconds to turn the backlight on or off. The cradle's HotSync button is HotSync in the Connections panel (Linux) or in the Connections sheet (Android). On the CLIÉ T415, F1 to F4 are the app buttons and, while its jog controls are shown, Page Up and Page Down turn the Jog Dial, End presses it and Home is Back.

The CLIÉ T415 plays FM MIDI and sampled audio through its Sony Sound Library. Sound controls in the app cover that audio and the Palm OS beeper.

**Hold** (TG50) latches the device's Hold switch, which turns off the screen and controls, and audio keeps playing. It's saved with the machine.

On Android a game controller presses the device's buttons. The d-pad and left stick are the five-way, A is select, L1, X, Y and R1 are the four app buttons and Select is Menu. To change them go to Settings → Controller, pick the machine's Set controls (or Game controller → Set controls in the running Settings sheet), tap a device button, then press the controller key. Each machine keeps its own map, as on the desktop. A machine set up before this version starts with the map its device had. Reset to defaults puts them back.

### Dana screen and keyboard

Dana keeps its wide screen in both phone orientations. Screen zoom and the
onscreen keyboard have separate sizes. Choose Fit to see the whole screen, or
a larger zoom for reading. Select Pan to drag the view; select Touch to use the
device's pen. On desktop, the middle mouse button pans and the wheel zooms while
panning. The machine keeps your zoom and position when the window changes size.

The keyboard choices are Automatic, Compact, Full Dana and Hidden. Automatic
uses the compact keyboard in a narrow window, the full keyboard when it fits,
and hides it when a physical keyboard is detected. Desktop starts with the
onscreen keyboard hidden. Full Dana remains available as a manual choice.

On the compact keyboard, use the symbols page for punctuation and Fn for Dana's
app and function keys. Tap a modifier once for the next key, again to hold it,
then once more to release it. The full keyboard uses held keys, including
multi-finger chords. Connecting a physical keyboard does not override an explicit
onscreen keyboard choice.

On desktop a host keyboard has these for the Dana keys it lacks. Ctrl is the
Dana's ctrl, Alt is function and the Windows or Command key is command; either
Ctrl works.

| Host keys | Dana key |
|---|---|
| Ctrl+F1 | Calendar |
| Ctrl+F2 | Address |
| Ctrl+F3 | To Do |
| Ctrl+F4 | Memo |
| Ctrl+F5 | Find |
| Ctrl+F6 | Menu |
| Ctrl+F7 | Apps |
| Ctrl+F8 | Send |
| Ctrl+Esc | Power |
| Ctrl+Shift+F1 to F8 | Function with that key: New, Cancel, Done, Note, Contrast, Calc, the Apps function key and Sync |
| PgUp, PgDn | Function+Up, Function+Down |

F1 to F8 and Esc on their own press the Dana's F1 to F8 and Esc. F11 and F12 stay
Frond's. In full screen on X11 Frond takes the desktop's shortcuts, so these reach the
Dana; Ctrl+Alt+F1 to F7 may still switch consoles.

These choices are saved with the machine. Android's Orientation setting chooses
portrait, landscape or following the phone; it does not rotate the guest image.
Panning is manual.

## Storage cards

The T|X, E2, E3, Zire 31, Zire 72 and rx1950 take an SD card, the TG50 a Memory Stick. The rx1950 takes cards from 32 MB to 2 GB. Format a new one as FAT16 on your computer first. The m125, m130, m500, c500, m505, m515 and m520 take one SD or MMC card, handled like the Zodiac and Dana cards in [Two-slot cards](#zodiac-and-68k-palm-cards). A card is its own thing, kept in the Cards drawer, and sits in one machine at a time. Delete a machine and its card stays in the drawer.

While a machine runs, Storage (the bar button, Ctrl+2 on Linux) lists its card slot, where the device has one, and Internal, the device's own databases on Palm OS. Each has Files…, the same file manager, see [Files](#files).

| | T\|X | E2 / E3 / Zire 31 | Zire 72 | TG50 |
|---|---|---|---|---|
| Card | SD | SD | SD | Memory Stick, Memory Stick Pro |
| New card sizes | 32 MB to 2 GB | 32 MB to 1 GB | 32 MB to 2 GB | 4 to 128 MB, Pro 256 MB to 2 GB |
| Images it takes | up to 2 GB | up to 1 GB | up to 2 GB | `.frondms`, Pro as raw `.img` |
| Import folder as card | yes | yes | yes | Pro only |

On the TG50 Sony Launcher runs apps from the card's Card category.

SDHC isn't supported, so 2 GB is the top. A new 2 GB card is 1886 MB, like a real one, and Palm OS formats it. New cards are blank, so let Palm OS format them. On the TG50 a blank stick gets Palm OS's Unrecognized Format prompt, and a Pro stick needs a saved machine.

### Zodiac and 68k Palm cards

The Zodiac and the Dana have two card slots, and the VZ Palms (m125, m130, m500, c500, m505, m515, m520) and the CLIÉ T415 have one. While the machine runs, Storage shows a Card 1 and a Card 2 row on the two-slot devices. Each row is the same as the one-slot card's: click or tap the name to pick a card from the drawer or make a new one, then Insert, Files…, Eject and Export image. The Zodiac takes SD cards. The Dana and the VZ Palms take SD or MMC cards, and New card offers MMC after SD. The T415 takes its Memory Stick the same way.

Each slot links its own card, so a machine holds at most one card per slot, and a card sits in one slot of one machine at a time. The Cards screen lists a card in a two-slot machine as "In Zodiac · Card 2", and Link to machines lists each slot. Take a card out of one slot and it can go in the other slot or another machine.

Add device has a Card 1 and a Card 2 choice for the Zodiac and the Dana: No card, or a free card from the drawer. They go in after the first start.

The write-protect switch is only on the TG50's Memory Stick. On the Dana, the VZ Palms and the T415 set protection in Cards before the card goes in.

Duplicate asks about the cards as for one card: Link, Copy or No card, for all of the machine's cards together. A machine's Export packs its cards, and importing makes a new card in the drawer for each, except on the Dana, the VZ Palms and the T415, where a machine saved with cards can't be exported or imported yet. Export each card on its own, or on the desktop use Export portable folder. A session saved before this update that has `sd2.frondsd` in it moves into Card 2 when it opens, and cards the older Dana, VZ and T415 saves kept in `dana-cards` move into the drawer.

On the Dana, the VZ Palms and the T415, Files… takes the card out, saves, and puts it back when you close it. Export portable folder… (desktop, while the machine runs) writes the machine with its cards as one folder. Keep it together: moving it to another filesystem or copying its files one by one isn't supported. Android has no portable folder. Save a Copy there asks you to take the cards out first, and a session saved by an older version with independent cards can't be duplicated, exported or imported. Export each card on its own instead.

### Dana USB port

<img src="images/desktop-dana-wifi.png" width="400" alt="The Dana's Network Log pinging the virtual router over its USB Wi-Fi adapter">

The Dana has one external USB port, and USB port in Connections (desktop panel, Android sheet) picks what is plugged into it: Off, Printer or Wi-Fi adapter. The choice is kept for the machine and applied at every start. Changing it while the Dana runs unplugs one and plugs in the other. The Dana Wireless offers Off and Printer only, as its Wi-Fi is built in, see [Dana Wireless](#dana-wireless).

With Printer, a print from the Dana is collected and "Print received" shows when it stops. Choose Save as PDF (desktop), Print, Save raw file or Discard. Only the Generic printer profile can be shown as pages.

The Dana can also print over infrared, see [Printing over infrared](#printing-over-infrared). With both on, "Print received" says which printer it came from. On Android, when both printers have a print waiting, one notice says "2 prints ready" and Show opens Connections, where each has its own choices.

With Wi-Fi adapter, the Dana sees a USB 802.11b adapter (a Microsoft MN-510) and the readout shows the link, for example "Connected, 10.0.2.15". To set it up, open Network in the Dana's Preferences:

- Make a new service, choose 802.11b and open its settings.
- Network Type is Access Point, and Access Point is "Use first available" or "Use specific AP" with the SSID `Frond`.
- Leave WEP off, or turn it on with any key, as Frond connects either way.
- In the IP settings keep DHCP.
- Connect. The Dana gets 10.0.2.15, the router is 10.0.2.2 and DNS is 10.0.2.3. Use 10.0.2.2 for a service on your computer.

Peer to Peer (ad hoc) can be chosen but finds nobody, so DHCP times out.

### Dana Wireless

The AlphaSmart Dana Wireless is its own device in the device list, with 16 MB of RAM and the Dana's built-in 802.11b module. It uses the same ROM file as the Dana (AlphaSmart-Dana-1.5.rom), the same screen, keyboard, buttons and two card slots, and the same import steps. Choose AlphaSmart Dana Wireless when you add the device, as the ROM itself says Dana. A ROM without the serial number token the Wireless needs is refused when it starts, with the reason shown.

Connections has a Wi-Fi row with On and Off for the built-in module, and a readout like "Connected, 10.0.2.15". It's kept for the machine and sent at every start. The USB port row offers Off and Printer. Set up Network in the Dana's Preferences as in Dana USB port above, using the built-in module; the network, address and limits are the same.

A session belongs to the device it was saved with, so a Dana session opens as a Dana and a Wireless session as a Wireless. Frond doesn't turn one into the other.

### Cards

Open Cards from the main menu on Linux, or from the home menu on Android. SD cards and Memory Sticks are listed by name with their size, and the marker lights while a card is in a machine. A linked card lists its machines.

- **New card** asks for a name, a type and a size. Cards over 128 MB need room for the whole card, with progress and Cancel.
- **Import card image** takes a raw `.img` (SD or Pro) or a `.frondms`. The type comes from the file, and you're asked when SD and Pro both fit.
- **Import folder as card** (Linux: a button in the Cards window, Android: the top menu) copies a folder from your computer onto a new card once, with its folders and long names. Pick the folder, then a name, type and size. The smallest size it fits is chosen, and smaller ones show Too small. A folder that is too big for any card, or has names a card can't hold, is refused. Classic Memory Sticks aren't offered. Later changes to the folder don't reach the card.
- The card's menu has Files, Rename, Duplicate, Export image, Link to machines, Take out and Delete. Export image writes `.img`, or `.frondms` for a classic stick. Delete asks first and the card's files are lost. Files, Duplicate, Export image, Take out and Delete wait while the card's machine runs. If Files finds an unfinished change that doesn't match the card, it offers **Discard unfinished change**, which drops that change and leaves the card as it was before it.
- **Link to machines** lets several machines share one card. Only one of them holds it at a time: the others show "Games is in Palm TX". Take it out of one machine and another can take it with Insert.
- **Take out** puts a card back in the drawer.

In a machine, the SD card or Memory Stick row shows the card's name or No card. Tap it to pick a card from the drawer, greyed when it is in another machine or too big for the device, or make a new one there. Changing the card ejects the old one first (close files on the device first, as Frond can't flush them), and the old card goes back to the drawer. A picked card is inserted at once.

Duplicating a machine with a card asks what to do with it: Link (the copy shares the card), Copy (a copy of the card) or No card. A machine's Export packs its card, and importing it makes a new card in the drawer.

Card controls in the Storage panel (Linux) or the Storage sheet (Android) (only the ones that fit the state show):

- **Eject** and **Insert** take the card out and put it back.
- **Export image** (once ejected) writes the card as an image.
- **Write protected** (Memory Stick) is set while ejected, and goes with the card.
- **Files** opens the card's files, see [Files](#files).

Don't eject or sleep the device while an app is writing quickly, as the SD driver can get stuck until you reset. FAT32 cards imported from `mkfs.fat` can be read but not written by the T|X.

### Files

<img src="images/android-internal-files.png" width="200" alt="The T|X's internal databases listed in Files on Android">

SD cards and Memory Sticks: Files opens the card in a file manager and changes it in place. In Cards it's on the card's menu, for a card in the drawer or in a machine that isn't running, and a card in a running machine shows Files… · In use. For the card of a running machine use Files in the Storage panel or sheet: it ejects the card (close files on the device first), and closing Files puts it back in, ejected again if it was out before.

- Open a folder by double-clicking it (tap on Android), go back with Up or the path bar, and jump to `/PALM/Launcher` or `/DCIM`. The top line shows the free space and the card's size.
- Sort by name, size or date. Select several with Ctrl or Shift, or Select all.
- **Add files** and **Add folder** copy from your computer, folders with everything in them. On Linux you can also drop files and folders on the list, and drag them out of it.
- **Export…** copies the selected files and folders to a folder on your computer. A name already there gets " (2)", nothing is overwritten.
- **Cut**, **Copy** and **Paste** move or copy on the card. **Rename**, **New folder** and **Delete** (it asks first) work as usual.
- When a name is already there you pick Replace, Skip or Keep both, with For all for the rest. Long jobs show progress with Cancel.
- Each change is written as you make it, and only what it touches. If Frond is stopped part way, the card is fixed the next time it's opened, with the change done or not.
- A write protected card can be browsed and exported only. While a card is open in Files it can't be moved, taken out or deleted. Files reads and writes FAT12 and FAT16, and refuses a FAT32 card.

On the T415, Files is beside Memory Stick… in the Storage panel and on the Memory Stick row on Android. It ejects the stick, takes it out of the machine and saves the session, so if Frond stops while Files is open the stick is still under Attach saved. Closing Files puts it back in, ejected again if it was out before.

A classic Memory Stick opens in Files only when its last write is finished; if not, put it in the TG50 once. A blank stick, new or put in a TG50 but never formatted, is formatted the way the TG50 does it the first time Files opens it.

Internal lists the databases in the device's RAM by file name, with their type and creator, while the machine runs. Add files installs PRC and PDB files (on Linux a dropped folder installs the files in it), Export… writes the selected databases to a folder as PRC and PDB files, and Delete removes them. There are no folders, so Add folder, Cut, Copy, Paste, Rename and New folder aren't there. As in Applications, the Palm refuses a database that is open or in ROM.

On a Psion Revo, Files opens its C: drive, headed **C: drive**, over the PLP link, see [Psion Revo](#psion-revo). It lists, adds files, exports, makes folders, renames and deletes, but has no Cut, Copy, Paste or Add folder. Delete takes files and empty folders.

## Connections

Each device only gets the connections it really has. A control it doesn't have yet is greyed out, with "Not available on the <device> yet". The Zire 72 has no serial port, so that row isn't shown, and on the 68k Palm and Dana rows for hardware they don't have aren't shown.

### Connections between Fronds

<img src="images/android-tx-connections.png" width="200" alt="T|X Connections on Android, infrared joined to a Tungsten E2 on a computer">

A connection is a link between two Frond installs on the same network, paired once. A machine's Infrared, Serial or Bluetooth setting can name a connection, and then the two Palms talk to each other through it, for example beaming a memo from a Tungsten E2 on a phone to a T|X on your computer. One link carries all the channels between two installs, and it only runs while a machine wants it.

Open Pairing… from the File menu on Linux or Connections from the Home ⋮ menu on Android. At the top, This Frond is the name other installs see, with Rename. Each install picks a name the first time. Under Connections are the paired installs, each with a status:

- Connected, with the round trip time and what it carries, for example "Connected · 4 ms · Infrared: Palm TX – Tungsten E2".
- Seen at 192.168.1.20, which means it's on the network but nothing is using the link.
- Not seen. When network connections are off it says "Not seen, network connections are off".
- Key changed, pair again, see below.
- Not paired on <name>, pair again, which means that install forgot you.

On Linux "This computer" is the first row. It joins machines running in different windows on the same computer, needs no pairing and is always there.

A row's menu (right-click on Linux, ⋮ on Android) has Rename, Address…, Bluetooth radio and Forget. Rename is only your name for it. Address… sets an address to try when the install isn't found by itself, and Forget removes the pairing, after which the other install shows "pair again".

Connections only takes links from this computer or phone unless you allow the network. To accept incoming links and use Nearby across the network, turn on **Allow incoming Frond links over the network**, in Settings on Android or at the top of Connections on Linux. On Android it applies when the link service next starts, so close Connections and stop any machines using it before reopening. On Linux it applies at once. Connections shows the listening addresses. Installs that already had paired connections before this setting existed keep it on, and new installs start with it off. On Linux `FROND_LINK_ALLOW_NETWORK=1` (or `0`) overrides the setting.

To pair, open Connections on both. The other install shows up under Nearby, and Pair (or Add by address… if it isn't listed, with an address like `192.168.1.20`) asks it for a code. It shows a 6-digit code, for example "dan-laptop wants to pair. Code 482 913", and you type that code in on the first one ("Enter the code shown on Pixel 8"). The code lasts 2 minutes. After 3 wrong tries, or once the code runs out, that install won't take a new pairing for a minute. Pairing swaps keys, and every later link checks them. If an install's key doesn't match, the row says "Key changed, pair again" and Frond doesn't link until you pair again. That happens after a reinstall, and it can also mean someone else is using that address.

Frond links over TCP and UDP port 5035. It only takes links from private, link-local and ULA addresses (`192.168.x.x`, `10.x.x.x`, `fe80::`, `fd..::` and the like), so a VPN works if it gives out addresses like those. A firewall that blocks 5035 on either computer shows the other as "Not seen". Allow both TCP and UDP on 5035.

Android asks for the local network permission when Connections opens and when a machine first starts with a connection set. Without it the status line says "local network access is off".

#### Using a connection

In a machine's settings (Edit settings… on Linux, Edit settings on Android) and in the Connections panel while it runs, the Infrared, Serial and Bluetooth rows list Off, the local choices, then the connections by name:

- Infrared and Serial: on Linux Off, Terminal (PTY), Wait for a peer, then This computer and the paired installs. On Android Off, Wait for a peer, then the paired installs.
- Bluetooth: Off, This Frond, then the paired installs. On Linux there is also Controller socket. This computer isn't listed, as machines on one computer share This Frond's radio.

Pick the same kind on both sides, for example Infrared on the E2 set to your phone's name and Infrared on the phone's machine set to the computer's name. A machine whose connection has been forgotten shows "Unknown connection" and acts as Off. The choice is saved with each machine and applied every time it starts.

The status line says what is happening:

- "Infrared: Pixel 8, joined to Tungsten E2", the other machine is there.
- "waiting for a machine on Pixel 8", the link is up or coming up but nothing on that install is set to you. It joins when the other machine starts.
- "Infrared on Pixel 8 is in use by Palm TX", only one machine per install can use a kind for a connection, and the first one has it. This is "busy".
- "Pixel 8 not found", and "device asleep", "device paused" or "port closed" when the far side is asleep, in the background or has closed its serial port.
- "key changed, pair again" and "pair again with Pixel 8" as in the list above.

Infrared is byte for byte, so Palm OS's normal Beam works, with the receiver on in both. Serial passes bytes with flow control, and the far Palm's port counts as open only once both ends are joined. Baud rate and the separate RTS and DTR lines aren't carried. A link that drops loses the bytes in flight. Changing the choice on a running machine takes effect at once.

Bluetooth over a connection uses one radio for the pair. Bluetooth radio in the row menu says whose it is, This Frond's or the other's, and Palms on both installs find each other through it. Moving the radio disconnects the controllers and they reconnect on their own. This Frond's radio is `btvirt`, which the Debian package and the Android app include. A source build looks in its build tree, see [Bluetooth](#bluetooth).

### Endpoints

Without a connection, serial, USB HotSync and infrared beaming have an endpoint setting:

- Off (the default).
- Terminal (PTY), where Frond prints a `/dev/pts/N` path for a terminal program or pilot-link (Linux only).
- Wait for a peer listens on a port on 127.0.0.1 and takes one client at a time.

The choice is saved with each machine. A status line shows the endpoint and whether a peer is connected. Changing the choice while the machine runs closes the old connection. Nothing from the host is saved in a session, and reset, true sleep and loading a session close the connection.

On Android, infrared, Bluetooth, serial, USB HotSync and the gdb server all go over the network, to another Frond or to the link tools below on a computer. Wait for a peer on Android has an Allow network peers switch. Without it the port only takes connections from the device itself, and the status line says "network connections are off". A Wait for a peer saved before the switch existed keeps taking network peers.

Android has no PTYs. Its USB HotSync row has Off, Wait for a peer (all addresses, port 5034, and it shows the phone's address) and Connect to an address, to reach a link tool on a computer. Serial and infrared have Wait for a peer too, on port 5023 and 5030 to start with, with the same switch, for pilot-link or a script on a computer (`link-pty.py PHONE:5023` gives it a PTY). Bluetooth on Android uses connections only.

The link tools stay for scripts and for USB HotSync from a phone:

- `tools/link-irda.py` joins two TCP endpoints. Each is a local port, `HOST:PORT`, or `listen:PORT`.
- `tools/link-pty.py` puts a PTY in front of a port for pilot-link and terminals.
- `tools/link-bluetooth.py` shares one `btvirt`.

A relay waits again after its peer goes, and Connect again retries.

### Network

The T|X has built-in Wi-Fi. On desktop and Android, the Tungsten E2 and Zire 72 can use the Palm Wi-Fi Card. In Storage, eject any memory card and choose **Insert Palm Wi-Fi Card**. Install the original Palm Wi-Fi Card driver in Palm OS. In Network, choose **Virtual Wi-Fi (Frond)**, then open Wi-Fi in Palm OS Preferences to join Frond. The card stays in the slot when you reopen the machine.

Tungsten E3 with the CloudPilot E3 v2 ROM uses the same card. Prepare its driver files with `python3 tools/prepare-e3-wifi.py WiFi_Installer1.2.prc e3-wifi-driver`. Install all the numbered PRCs from that folder, then soft reset Palm OS. Insert the card and join Frond as on the E2.

The 68k Palms connect over PPP on their serial port, see [68k Palm serial and PPP](#68k-palm-serial-and-ppp). Choose a mode before opening a network app:

- Virtual Wi-Fi (Frond): turn on Wi-Fi in Palm OS, scan and connect to the open **Frond** network. A virtual router gives it an address, DNS and IPv4 through the computer's or phone's connection, with no root, bridge or Wi-Fi adapter needed. The router is 10.0.2.2, so use that for a service on your computer. Blazer loads HTTP pages, but its old HTTPS is refused by most sites. For Network HotSync run `pilot-xfer -p net:127.0.0.1 -l` and enter 10.0.2.2 as the PC address in the Palm's HotSync setup.
- Internet via host: forwards some 68k NetLib calls to host sockets. Blazer's Wi-Fi workflow doesn't work this way, use Virtual Wi-Fi.
- Simulated echo server, Simulated connection timeout and Simulated disconnection are fixtures for testing apps. The echo server answers on `frond.test` port 7.

The mode is saved. Live connections close when the machine resumes, so reload or reconnect in the app.

### Serial port

The serial port (the T|X, E2 and E3 connector, the TG50 and the 68k Palms' cradle) goes to a PTY or a TCP port. Open the path with `screen` or `minicom`, or connect to the port, for example `nc 127.0.0.1 5023`. Peers get CTS, DSR and DCD while connected, RTS flow control is honoured, and bytes sent with no peer are dropped. On Android the serial port goes to another Frond through a connection.

Serial HotSync works on the E2 with pilot-link (`pilot-xfer -p /dev/pts/N -l`): put the serial port on a PTY, press HotSync in the Connections panel (Linux) or in the Connections sheet (Android) on the T|X, E2 or E3, which pulls the connector's HotSync line low for half a second like the cradle button. The Palm starts HotSync and pilot-link answers. The T|X's and E3's serial HotSync isn't tested.

### 68k Palm serial and PPP

On the CLIÉ T415, set USB to Off in Connections to use Serial for HotSync. Use the HotSync button in Connections to start it.

A 68k Palm's serial port is the cradle connector, set to Off, a PTY or a TCP port like the other serial ports. Serial HotSync works with pilot-link on that path (`pilot-xfer -p /dev/pts/N -l`): press HotSync in the Connections panel, then start HotSync on the Palm. Infrared beaming works as on the other devices.

A 68k Palm reaches the network with PPP over its serial port. On Android set **Serial port** to **Direct PPP** in **Edit settings** or **Connections**, then set up Palm OS as described below. The built-in router gives the guest 10.0.2.15, with DNS at 10.0.2.3.

On desktop the Serial list has **Direct PPP** too (or `--serial ppp`), or connect a host PPP server to a PTY or TCP port:

```sh
out/frond-68k iiix.frond --serial pty     # prints: serial: pty /dev/pts/N connected
out/frond-68k iiix.frond --serial tcp:5000
```

Host with slirp (no root). Install Debian's `slirp` package (and `socat` for a TCP serial port), then run slirp on the port:

```sh
tools/palm-pppd.sh /dev/pts/N
tools/palm-pppd.sh tcp:5000
```

slirp gives the guest 10.0.2.15 and DNS through 10.0.2.3, and makes the guest's connections from the host as an ordinary user, so nothing else needs setting up. Add `--log DIR` to keep slirp's debug log and its packet and connection counts in `DIR/slirp_debug`. The script needs a C compiler: Debian's 64-bit slirp exits on its first idle wait, and `tools/slirp-select-fix.c` is preloaded to fix that. The second argument is the speed, 57600 by default.

Host with pppd (root). pppd needs root, or the `dip` group and `/dev/ppp` (the `ppp_generic` module):

```sh
sudo tools/palm-pppd.sh --pppd /dev/pts/N
```

The guest gets 10.68.0.2, the host is 10.68.0.1 and the DNS server is the host's first one from `/etc/resolv.conf`. For the guest to reach past the host, turn on IP forwarding and NAT, for example:

```sh
sudo sysctl net.ipv4.ip_forward=1
sudo iptables -t nat -A POSTROUTING -s 10.68.0.2 -j MASQUERADE
```

On the Palm, on OS 3.5 and later:

1. In Prefs, Network, pick a service (or make a new one) and set Connection to Direct Serial. Leave the user name empty.
2. In Details, connection type PPP, Query DNS on, IP address automatic, and an empty login script.
3. Tap Connect. The panel shows the connection come up and the button turns into Disconnect.

On 3.1 set the modem to Direct Connect if it's offered and the phone to `00`.

On the PalmPilot Professional with OS 2.0, choose the **Windows RAS** service in **Prefs → Network** and enter `00` as the phone number. Set Frond's serial port to **Direct PPP**.

Programs that use NetLib, like a web clipping app or a telnet client, then work until you tap Disconnect or the machine sleeps. They also dial by themselves when the service isn't connected yet.

### Dial-up modem

<img src="images/desktop-iiix-modem-hotsync.png" width="300" alt="The Palm IIIx doing a Modem HotSync, online at 33600">

Set **Serial port** to **Modem** in **Edit settings** or **Connections** on a machine that offers it. Configure the connection in Palm OS as you would for the snap-on modem. The Pilot and PalmPilot modem runs at 14,400 bps. The Palm IIIx modem runs at 33,600 bps. The line driver has to be on, so the modem only works while a program has the serial port open.

1. Palm OS 3.1: the Modem panel's defaults (Standard, 57,600 bps) work. In Prefs, Network set the service's phone number to anything, for example `5551234`.
2. Palm OS 3.5 and 4.1: open Prefs, Network, pick a service and set its Connection to the built-in Palm Modem US/Canada (the Modem settings it comes with work). Set the phone number to anything.
3. In Network details set PPP, Query DNS on, IP address automatic. With the Unix template the user name and password can be anything, with Windows RAS leave the script empty.
4. Tap Connect. The state line under Serial port goes from "Modem: idle" to "Modem: dialling" to "Modem: online at 33600".

On the PalmPilot Professional, choose **Windows RAS** in **Prefs → Network**, give the service a phone number such as `5551234`, and tap **Connect**. A network app can also dial the service when it opens the connection.

Disconnect hangs up. Loading a session saved while online gives NO CARRIER, as if the line dropped, but Palm OS keeps thinking the link is up until you tap Disconnect and Connect in Network. The guest is 10.0.2.15, the router 10.0.2.2 and DNS 10.0.2.3.

### HotSync by modem

On Linux and Android, assign the machine a Sync Manager profile and set **Serial port** to **Modem**. In the HotSync app select **Modem** and dial 4687962 to sync straight to that profile. For Network HotSync, set **Connection** to **Network** in **Sync settings**, then tap Frond's HotSync button or reopen the machine. Use 10.0.2.2 as the Primary PC Address in the guest and select the dial-up service in **Modem Sync Prefs**.

On Linux a machine without a profile can HotSync with pilot-link two ways. The state line shows the PTY for the first, for example "Modem: idle, HotSync on /dev/pts/5".

- Modem Sync to a number: dial 4687962 (HOTSYNC on a keypad) and the call goes straight to that PTY. Run `pilot-xfer -p /dev/pts/5 -l` (or another pilot-link command), then in the HotSync app tap Modem, enter 4687962 as the phone number, keep Palm Modem US/Canada and tap the HotSync button. With a dial prefix like `9,` it still works.
- Network HotSync: set up a dial-up connection as above. In the HotSync app open Menu, Primary PC Setup and enter 10.0.2.2 as the Primary PC Address and any name (a Modem Sync with `pilot-install-netsync -p /dev/pts/5 -e -n frond -a 10.0.2.2` sets the same). Then tap Modem, Menu, Modem Sync Prefs, Network, then Select Service and pick your Network service. Run `pilot-xfer -p net:127.0.0.1 -l` and tap the HotSync button: the Palm dials the service and reaches pilot-link through 10.0.2.2.

### Mobile phone over infrared

Devices with an infrared phone can use Mobile phone in the Infrared list (Linux, and Android in Edit settings and the Connections sheet) instead of Off or a connection. Frond then plays a phone with a modem, reached over IrCOMM, and the Palm gets the same internet as with the dial-up modem. Detach the infrared keyboard first, as they share the port. Mobile phone needs Palm OS 3.3 or later.

1. Palm OS 3.5: in Prefs, Connection, make a new connection with Via IrCOMM to Modem. Use it from Network as above.
2. Palm OS 4.1: use the built-in IR to Phone connection.
3. Dial any number, with PPP and Query DNS as above, and Connect.

On a Zodiac, make a new connection in Prefs → Connection. Set **Connect to** to **Modem** and **Via** to **Infrared**, then select that connection in the Network panel.

The state line reads "Mobile phone: idle", "linked" once the Palm has found the phone, "dialling", then "online at 33600". It takes about 5 to 20 seconds to come up. Infrared beaming to another Frond is off while Mobile phone is on.

### Mobile phone over Bluetooth

Devices with Bluetooth can use **Mobile phone** in the Bluetooth list on Android and Linux. Look for "Frond Phone", which offers Dial-up Networking and has the same modem and internet as the infrared phone. With a Sync Manager profile assigned, the phone uses a radio private to the running machine. Without one, on Linux, the phone shares This Frond's radio.

1. In Prefs, Connection, make a connection to a phone via Bluetooth, and find Frond Phone with Device. Pair with the passkey 1234.
2. Dial any number, with PPP and Query DNS as above, and Connect.

The phone status shows "idle", then "dialling" and "online at 33600" during a call. The Android app and Debian package include the phone. A Linux source checkout builds it with `make bluetooth-opp-peer` once `btvirt` is built.

For Zodiac Network HotSync over Bluetooth dial-up on Android and Linux, assign a profile in **Sync settings** and select **Mobile phone**. To use the phone with something else on Linux, start the phone peer with a Sync Manager folder:

```sh
build/bluetooth-opp-peer/bluetooth-opp-peer RADIO-SOCKET --dun --sync-folder PROFILE-FOLDER
```

Add `--sync-profile NAME` to choose a profile. On the Zodiac, set the Primary PC address to `10.0.2.2` in HotSync. Select **Modem**, then **Network** in **Modem Sync Prefs**, choose the Bluetooth dial-up service and start HotSync. A large database can hit the reply timeout during backup.

Modem and phone by device:

| | Modem on serial | Mobile phone on infrared | Mobile phone on Bluetooth |
|---|---|---|---|
| 68k Palms | yes, Palm OS 3.1, 3.5, 4.1, not the m100 and m105 | yes, Palm OS 3.5 and 4.1 | no |
| T\|X, TG50, E2, Zire 72 | no | yes | yes, Android and Linux |
| Zodiac 1 and 2 | no | yes | yes, Android and Linux |
| Tungsten E3 | no | no | no |
| Dana, Dana Wireless | no | no | no |

### USB HotSync

Plugs the device's USB port into the computer. On Android use Wait for a peer, turn on **Allow network peers**, then `link-pty.py PHONE:5034 --link /tmp/palm-usb` on a computer. Start HotSync on the Palm (Local, Cradle/Cable), then run pilot-link, for example `pilot-xfer -p /dev/pts/7 -l`. The status line shows the bus step, and "enumerated" means it's ready. HotSync takes 15 to 20 seconds to start. pilot-link only opens serial devices, so for a TCP port or a Unix socket put a PTY in front with `tools/link-pty.py PORT` or `tools/link-pty.py unix:PATH` (a plain `socat` PTY doesn't work). pilot-link can also start a few seconds after HotSync. Changing the setting or loading a session unplugs the cable and plugs it back in.

### Sync Manager

Open a Palm OS machine that has a **HotSync** button in the top bar. Click it to sync to its assigned profile. Frond asks for a profile the first time. In a stopped machine's **Edit settings**, or in **Connections** while it runs, open **Sync settings** to change the profile or choose a direction for each kind of data. An overwrite applies on the next successful sync of that kind.

Open **Sync Manager** from **…** on Android or from **…** or **File** on the desktop. Select a profile to view or edit its contacts, calendar, tasks and memos, manage queued installs and see which databases were backed up. Profiles can be shared by several machines. Each HotSync backs up every database on the device, apps included. To restore after a hard reset, choose the backup device, queue a restore to the reset machine and HotSync again, then tap Reset when the device asks. A queued restore can replace databases on the target device.

Use Frond CSV to keep all fields and data when exporting records. Contacts also support vCard, calendar and tasks support iCalendar, and you can import or export a memo as a UTF-8 text file. iCalendar supports single-day appointments and tasks without repeats or alarms. Records with repeats or alarms can be exported as CSV.

**Connections** can route a Palm OS serial, USB or infrared link to **Sync Manager** so you can start HotSync from the handheld. USB and serial HotSync can still go to a PTY or TCP port for external tools.

#### Queue applications from an installer

In Sync Manager, open **Install queue** and choose **Queue files…** on desktop or **Queue install** on Android. Pick a Palm database, a Windows Mobile CAB, a ZIP or a Windows installer with an embedded CAB. For an archive or installer, choose the files for your device. Some Windows installers contain CABs for several processors. The rx1950 uses ARM. ZIP files can contain other ZIP files or Windows installers. On desktop, install 7-Zip to open 7z and RAR archives and unpack installers it supports. On Linux and macOS, unshield adds InstallShield cabinets and msiinfo from msitools lets Frond read the file names inside MSI cabinets. Keep external MSI cabinets beside the MSI. Install innoextract to unpack supported Inno Setup installers on desktop. On Linux, 7-Zip also prepares the InstallShield setup bundled in older WinZip installers before running it through Wine.

On desktop, **Run Windows installer…** opens an EXE or MSI that expects Palm Desktop or ActiveSync. Choose which one it expects and finish its setup, then pick the files it hands over. If a Palm installer leaves a background app running, close any remaining installer windows and click **Finish** in Frond. On Linux this needs Wine and the Windows shims beside Frond. `make desktop` builds the shims into `out/installer-shims` when the MinGW-w64 C++ compiler is installed, and the deb and AppImage carry them. When something is missing, the button stays grey and its tooltip and a line under the Install queue say what (Wine, wineserver or the helpers). **Queue files…** on a setup program with no install files inside points you to this button. If a Palm installer registers a conduit, Frond keeps it with the selected sync profile and runs it during HotSync. On Linux, that profile keeps the Wine files the conduit needs. If several Palm users sync to the profile, choose one for the installer’s desktop files. Clear **Run Palm conduits** in **Install queue** to skip them for the profile. Retry an interrupted Palm installer in the same profile. Frond pauses that profile’s conduits on Linux and all profiles in that sync folder on Windows until the installer finishes. If Frond offers **Finish**, close the installer’s remaining windows before choosing it. On Windows, some installers, such as Documents To Go and SimCity 2000, only finish when Frond runs as administrator. Otherwise choose **Extract files**.

Documents To Go needs a first desktop run for the handheld’s Palm user. HotSync once to record the user. If setup opens the desktop and shows a missing-component warning, dismiss the warning and close the app. After setup, select the same sync profile and use **Run Windows installer…** to open the installed `DocsToGo.exe`. On Linux, look for it in the profile’s `conduits/wine/drive_c/Program Files/Documents To Go` folder. Some Wine prefixes use `Program Files (x86)`. Choose **Palm Desktop** and select the same Palm user if asked. Dismiss the vendor’s optional handheld-app window, close Documents To Go and HotSync again. Use Frond’s install queue for the handheld apps.

### ActiveSync

On the rx1950, click **ActiveSync** in the top bar to connect to the assigned profile. It uses USB by default. Choose **Serial** under **Connection** in the machine’s sync settings to use the serial cable. Use **Sync Manager** to queue a Windows Mobile CAB. ActiveSync sends one CAB at a time to the installer on the device, where you can finish the installation. Contacts, calendar, tasks and contact pictures sync. The first time a device connects, Frond asks whether to set up a partnership, like desktop ActiveSync. **Set up** pairs it in that sync, so its ActiveSync app shows the last sync. **Connect as guest** skips the partnership and Pocket Outlook, while queued CABs and Files still go, and isn't asked again. Use **Pair on next sync** or **Cancel request** next to **Partnership** in the sync settings to change it later. ActiveSync is available on Windows, Linux, macOS and Android.

Enable **Files** in the sync settings, or run `frond-sync files PROFILE` to make and print the profile’s Files folder. ActiveSync exchanges files in it with `My Documents\Frond Sync` on the device. It exchanges files up to 16 MB with portable ASCII names. Once both copies match, edits and deletions go both ways. If both sides change before the next sync, Frond keeps both versions and reports the difference in the sync log. Make the two copies match to resolve the difference. Previous copies of files Frond replaces or removes are kept in the `.frond-recovery` subfolder on the side that received the change.

To sync a Windows Mobile note, save or move its `.pwi` file to `My Documents\Frond Sync`. Supported notes appear in the profile’s **Memos** under **WM5 Notes**. To send a new memo to the rx1950, give it the **WM5 Notes** category. Use a file name with plain ASCII characters. Frond syncs typed notes at any zoom, with line breaks, printable ASCII, Latin-1 characters and the euro sign. A memo edit saves the note at 100% typing zoom. Ink, recordings, blank space added by tapping below the text and other layouts stay as files. Private and archived memos stay out of this exchange. If a linked memo and its file have different edits, make them match and sync again.

For external file tools on Linux, you can use SynCE (`synce-core`: `dccm` and tools like `pls`, `pcp` and `pstatus`). With the built-in ActiveSync idle, use **Connections** to switch USB off and on for SynCE. `dccm` runs as root, as SynCE installs it, since it listens on port 990. Frond doesn't make the udev event SynCE waits for, so tell `dccm` about the device yourself:

```
dbus-send --system --print-reply --dest=org.synce.dccm /org/synce/dccm/DeviceManagerControl \
  org.synce.dccm.DeviceManager.Control.DeviceConnected string:/frond0 string:DEVICE_IP string:LOCAL_IP boolean:RNDIS
```

- **USB.** Set USB to On. Windows Mobile's USB is a network link (RNDIS), and its connections to the computer come out on 127.0.0.1. Once it has its address (a few seconds after the cable goes in), send the call above with `127.0.0.1`, `127.0.0.1` and `true`. `dccm` then sends its connect request to 127.0.0.1:5679, which Frond passes to the handheld, and ActiveSync connects. Only one Frond can take port 5679 at a time; another one says so in the log and connects without it.
- **Serial.** Set Serial to a PTY and run `tools/palm-pppd.sh --activesync /dev/pts/N 115200` on it. The handheld's connections go to 10.0.0.233, so give the computer that address first (`sudo ip addr add 10.0.0.233/32 dev lo`). Send the call above with `10.0.2.15`, `10.0.0.233` and `false`, then put the cable in.

Once connected, `pls` lists the handheld's files and `pstatus` shows its version, memory and power. With the USB cable in, Windows Mobile shows the battery charging, as the rx1950 charges from USB. Only RAPI is tried: a partnership with Outlook data needs a sync engine, which isn't part of `synce-core`.

The common USB host submits the next request in a direction 1 ms after completing
the previous request. This limits transfers to roughly 8–64 kB/s per
endpoint direction, depending on packet size, across all common-host devices.

### Psion sync

On a Psion Revo the top bar has a **Sync** button. Click it to sync the Revo's Contacts and Agenda with a Sync Manager profile, the same one a Palm or Windows Mobile device can use, so they share records. Frond asks for a profile the first time. Open **Sync settings**, in **Edit settings** or **Connections**, to change the profile or pick a direction for **Contacts**, **Calendar** and **Tasks**. The Agenda gives the Calendar and Tasks, and there are no Memos. A Revo has no connection choice and Sync Manager hides its Backups and Install queue.

- Open Contacts on the Revo once first, so its file exists. The Agenda is C:\Documents\Agenda. If that doesn't exist yet, only Contacts sync.
- Frond closes Contacts, Agenda and the other programs during the sync and starts them again. A new alarm only reaches the alarm server when Agenda is next opened.
- The profile only keeps its changes once the whole sync has worked. If it fails or you cancel, the Revo and the profile both go back to how they were. Cancel is in the busy dialog on Android and on Linux. Backup, restore and file copies have the same Cancel.
- The result line says how many went each way, for example "Contacts synced: 2 to the Psion, 5 from it, 1 deleted." A change made on both sides is kept as a copy. The Agenda line also says what it left alone.
- Contacts map title, names, company, job title, web page, notes, both addresses and the phone and e-mail fields. The Birthday, the display name and fields Frond doesn't know stay on the Revo as they are.
- The Agenda maps timed and untimed entries, events, anniversaries, repeats a Palm can hold (with their exceptions), alarms on timed entries, titles and notes, and private entries as secret. To-dos become tasks, with the to-do list as the category. Repeating entries a Palm can't express, entries over several days, repeating to-dos and alarms over 99 minutes, hours or days stay on the Revo, and the result line counts them.
- Titles and notes with formatting are read as plain text. They are kept as they are until you change the text on the Palm side, then they're written plain.
- The Contacts file grows a few kilobytes with each sync that changes something, as it isn't compacted.
- An Agenda file kept somewhere else through Agenda.ini isn't found.

### Infrared

Infrared beaming links two Frond machines through a connection, see Connections between Fronds above. Detach the infrared keyboard first, as they share the port. Set Infrared on each machine to the other install (or This computer for two windows on one computer) and use Palm OS's normal Beam command. Both Palms must be awake and the receiver needs Beam Receive on.

### Printing over infrared

<img src="images/desktop-dana-print.png" width="400" alt="A PrintBoy test page received from the Dana over infrared">

Every device with infrared can print to Frond as an IrDA printer. Pick Printer in the Infrared list (Linux: the Infrared beaming row, and Edit settings…; Android: Infrared beaming in Connections, and Edit settings). The choice is kept for the machine and applied at every start. Detach the infrared keyboard first, as they share the port.

A print app that finds IrDA printers sees "Frond Printer". On the Dana, PrintBoy does: in its setup choose the IrDA port for your printer, then print as usual. Other IrDA print apps work the same way, and so do apps that print to the infrared serial port (IrCOMM).

Each print is collected and "Print received" shows when it stops, with the same choices as the Dana's USB printer: Save as PDF (desktop), Print, Save raw file or Discard. On Android a notification shows if Frond is in the background. More printing adds to the same job until you choose one. Only the Generic printer profile can be shown as pages, so for a printer's own language (PCL, ESC/P) use Save raw file. Changing the Infrared choice while a print is waiting or still coming in asks first, as it throws the print away. Nothing waiting is saved with the machine.

On Linux you can still put each machine on Wait for a peer with a different port and join them yourself, for scripts:

```sh
python3 tools/link-irda.py 5030 5031
```

`link-irda.py` reconnects when a device wakes.

### IR HotSync

Every Palm OS device with infrared can HotSync over infrared to its Sync Manager profile, the Zire 72 and TG50 included, which have no other HotSync in Frond. The Dana's ROM has no IR connection for HotSync. Assign the profile in **Sync settings** first, then pick **Sync Manager** in the Infrared list (Linux: the Infrared beaming row; Android: Infrared beaming in Connections, or the machine's settings). In the HotSync app choose **Local**, set the list under the icon to **IR to a PC/Handheld** and tap the icon. The Palm finds "Frond" and syncs as it would in the cradle, only slower, so a full backup of a T|X takes a while. IR HotSync is always started from the Palm; Frond's Sync button uses the cradle, so a device without one has no Sync button. It needs Palm OS 3.3 or later; the Palm III's 3.0 ROM has no IR HotSync, so Frond leaves Sync Manager out there once the machine has run. Detach the infrared keyboard first, as they share the port.

### Infrared keyboard

Infrared keyboard (Attached) makes your keyboard a Palm Universal Wireless Keyboard, on the T|X, E2, E3, Zire 72 and TG50. It needs Palm's Universal Wireless Keyboard driver 1.13 in the Palm (the infrared one, not the Bluetooth Palm Wireless Keyboard driver), which Frond doesn't include. Install it, reset when it asks, open Keyboard in Palm OS and set Status to ON. Then attach the keyboard (the Machine menu on Linux, the corner menu on Android) and type in the device window. If the driver isn't in the Palm when you attach the keyboard, Frond says so. While it's attached every key goes to the driver, arrows included, so with the driver off nothing you type reaches the Palm. Left Alt is Fn and right Alt is AltGr, and the layout follows physical US keys, so pick the matching one in the driver. F1 to F4 and Escape keep their button and power uses. The attachment is saved with the machine.

### Palm Portable Keyboard

Serial port set to Palm Portable Keyboard plugs Palm's folding cradle keyboard into the PalmPilot Personal and Professional, the Pilot and PalmPilot with 2 MB Upgrade, Palm III, IIIx, IIIe, IIIxe and IIIc, on Linux and Android. It needs Palm's Keyboard.prc driver in the Palm. Use version 1.5 on Palm OS 2.0. Install the driver, enable it in the Keyboard app and reset. The keyboard pulses the HotSync line when it's plugged in or a key wakes it, and the driver opens the port and takes it, so no HotSync starts. Type in the device window on Linux, or on a hardware or the on-screen keyboard on Android. Left Alt is Fn, right Alt is Alt and the Windows key is Cmd. F5 to F8 are the four application keys, F9 is Done, Page Up and Page Down scroll. F1 to F4 and Escape keep their button and power uses. The state line under Serial port says "Keyboard: ready" while the driver listens and "Keyboard: low power" between keys, as the driver closes the port when idle. "Keyboard: no driver answered" means the driver isn't there or is off.

### Bluetooth

Bluetooth is off by default, and uses the original Palm Bluetooth stack against a virtual controller from `btvirt`. Set Bluetooth to This Frond and Frond runs `btvirt` for you, then turn Bluetooth off and on again in Palm OS (Sony Preferences on the TG50). Do that again after any change to the Bluetooth setting or its connection, or the Palm won't find anything. Set Discoverable to Yes on the receiving Palm. The status shows the radio and the link state. Each machine gets its own virtual controller, with an address saved in the machine so pairings and trusted devices stay. Only machines on the same radio can see each other, so two machines on one computer set to This Frond find each other. To reach another install, pick a connection, see Connections between Fronds above. Frond never touches a real Bluetooth adapter.

The Debian package and the Android app include `btvirt`. A source checkout builds it once (needs Git, a C toolchain, autotools, pkg-config and the GLib, D-Bus and readline headers):

```sh
python3 tools/build-bluetooth-provider.py --fetch
```

On Linux, Controller socket takes the absolute path of the `bt-server-bredr` socket of a `btvirt` you run yourself, for example `build/bluetooth-sockets/bt-server-bredr` after `install -d -m 700 build/bluetooth-sockets` and `build/bluetooth-provider/emulator/btvirt -s"$PWD/build/bluetooth-sockets"`. Keep that socket private to your user.

Identities: the T|X's address comes from its image, so two clones of one T|X image look like the same device. Use images with different addresses, or mix models. The E2, Zire 72 and TG50 are given a new address each time they connect, so trusted devices don't carry over. The Zire 72 makes one up the first time and keeps it in the session, so don't copy a session to run two.

Tested: discovery, sending a Memo or file by Bluetooth (OPP), PIN and Trusted Devices on all four, and serial (SPP) on the T|X, E2 and TG50. TG50 payload transfers aren't checked on Android. Other Bluetooth networking (LAN access, PAN) and other profiles aren't supported.

## Availability and limits

What each device has, beyond the Devices table in the [README](../README.md#devices). The Zodiac and the Danas are under [Device notes](#device-notes). See [Sharp Zaurus SL-C3000](#sharp-zaurus-sl-c3000) for the Zaurus.

| | T\|X | E2 | E3 | Zire 72 | TG50 | 68k Palms | rx1950 | Psion Revo |
|---|---|---|---|---|---|---|---|---|
| Sound | yes | yes | yes | yes | yes, see below | yes, piezo | yes | yes |
| Low-latency audio | yes | yes | yes | yes | shorter queue | | shorter queue |  |
| Microphone | | | | yes | yes | | yes |  |
| Network | Virtual Wi-Fi, IR and Bluetooth dial-up | Virtual Wi-Fi card, IR and Bluetooth dial-up | | Virtual Wi-Fi card, IR and Bluetooth dial-up | IR and Bluetooth dial-up | Direct PPP, modem and IR dial-up where supported | Virtual Wi-Fi | IR and dial-up modem |
| Serial port | yes | yes | yes | not offered | yes | yes | ActiveSync | yes, the dock |
| USB HotSync | yes | yes | yes | yes | yes | | ActiveSync |  |
| Infrared beaming | yes | yes | yes | yes | yes | yes | yes | yes |
| Infrared keyboard | yes | yes | yes | yes | yes | | |  |
| Mobile phone (infrared) | yes | yes | | yes | yes | yes | | yes |
| Dial-up modem | | | | | | yes, not m100, m105 | | yes |
| Bluetooth | yes | yes | | yes | yes | | |  |
| Camera | | | | yes | | | |  |
| Hold | | | | | yes | | |  |
| Card | SD | SD | SD | SD | Memory Stick, Pro | SD or MMC on the m125, m130, m500, c500, m505, m515, m520, else none | SD | none |

### Device notes

Choose **Pilot 1000** for 128 KiB of RAM or **Pilot 5000** for 512 KiB. Both use the same Palm OS 1.0 ROM. The PalmPilot Personal has 512 KiB and the Professional has 1 MiB. Each uses its own Palm OS 2.0 ROM.

All four have serial cradle HotSync, piezo sound and a greyscale screen with contrast. Hold the power button to toggle the backlight on the Personal or Professional. The Professional has the Palm OS Network panel for PPP.

On the Pilot 1000 and 5000, tap the Menu silkscreen button and choose **Edit → Keyboard** to open the onscreen keyboard.

On Linux, set the serial port to PTY and use `PILOTRATE=57600 pilot-xfer -p /dev/pts/N -l`, then press the cradle HotSync button in Connections. For modem HotSync, assign a Sync Manager profile and set the serial port to **Modem**. On the Pilot 1000 and 5000, open **Modem Setup** in **HotSync**, select **Megahertz** and enter 4687962 in the phone number field. On the PalmPilot Personal or Professional, tap **Enter phone #** in **HotSync** and enter 4687962. Tap **Modem Sync** to start the backup.

For the Palm 2 MB Upgrade, choose **Pilot 1000/5000 with 2 MB Upgrade** or **PalmPilot with 2 MB Upgrade** and use the Palm OS 3.0 ROM from the card's updater. Both have 2 MiB of RAM, infrared beaming and writable flash. Flash changes are kept in the session. The original Pilot has no backlight.

The T|X plays videos in Media. On a slower computer use the Fast engine for it. HotSync over its serial port isn't tested.

The Zire 72 has no serial port, same as the real one. Its Camera shows a test pattern, a picture or the phone's front or back camera on Android, or a webcam on Linux desktop: pick it in the Camera row of the Display panel or sheet (Webcam is greyed when there is no /dev/video device you can open). It goes back to the test pattern on a save, sleep, or when the webcam goes away or the app is left, and the row says why. Video isn't tested with a picture or camera. Its microphone is the built-in one that Voice Memo uses, with no choice of input.

The TG50 plays beeps, alarms and Sony Voice Recorder audio. Its early Palm OS 5 has no standard Palm SndStream, same as the real one, so SunVox needs Modern Clie Audio 2 installed first. The remote control, MagicGate and Memory Stick audio aren't there yet. Serial works at 9600, 57600 and 115200 baud. HotSync over the serial port isn't tested on it.

The Tapwave Zodiac plays sound and takes two SD cards, see [Zodiac and 68k Palm cards](#zodiac-and-68k-palm-cards). It has infrared beaming, Bluetooth (tested with sending files and InkStorm multiplayer) and HotSync over USB or the serial cradle, each to a PTY or TCP port. In Connections, turn on **Cradle attached** to dock the Zodiac, then use **HotSync** to press the cradle button. A connected virtual USB cable also docks the Zodiac. Bluetooth dial-up and Network HotSync use the [virtual mobile phone](#mobile-phone-over-bluetooth).

The 68k Palms, from the Palm III to the m520, the Dana and the CLIÉ T415, run in their own runner, `frond-68k`, on Linux and Android. They have a backlight, serial with the cradle's HotSync button, infrared and, on the grey ones, the screen contrast. Serial HotSync is tested with pilot-link on a 68k Palm (install, fetch, backup). Networking is PPP over the serial port or the dial-up modem, see [68k Palm serial and PPP](#68k-palm-serial-and-ppp). They have no Fast engine and no Bluetooth or Wi-Fi, as on the real ones. The m125, m130, m500, m505, m515, m520, WorkPad c500 and CLIÉ T415 also support USB HotSync. The m520 can time out on writes larger than its 8 KiB HotSync queue. The m125, m130, m500, c500, m505, m515 and m520 have an SD or MMC slot, the others have no card. The IIIc, m130, m505, m515 and m520 have colour screens, the rest are grey. The grey ones show the backlight as a green panel. The debugger works with prc-tools' gdb, see [68k Palms](developer-reference.md#68k-palms-frond-68k).

The AlphaSmart Dana has the wide screen, the built-in keyboard, sound, infrared beaming, two SD or MMC slots and a USB port for a printer or a USB Wi-Fi adapter, on Linux and Android. The Dana Wireless has the same, with Wi-Fi built in instead of the adapter. See [Dana screen and keyboard](#dana-screen-and-keyboard), [Dana USB port](#dana-usb-port) and [Dana Wireless](#dana-wireless). Its USB computer link is there through the native localhost debug path, and the app's USB computer controls stay greyed out. Peer to Peer (ad hoc) Wi-Fi finds nobody. On Android a Dana session with cards in it can't be copied or imported yet, but each card can still be exported.

The HP iPAQ rx1950 runs Windows Mobile 5, with sound, the microphone and an SD card. Its Wi-Fi joins Frond's access point in the Virtual Wi-Fi network mode, and infrared beams files to another rx1950 or a Palm OS device. It connects to Sync Manager over USB or the serial cable. On Linux, it can also use SynCE. See [ActiveSync](#activesync). It has no Bluetooth, same as the real one. The installed program list isn't done yet.

Microphone (Zire 72, TG50 and rx1950) is off each time it starts. Turn it on under Microphone in the ⋮ menu (Android) or the Machine menu (Linux) while the machine runs. Android asks for permission the first time and arms it when you return to the device. Saving, file work, stopping, reset, sleep and leaving the app turn it off again. On Linux, hiding the device window does too.

### Psion Revo

The Revo, Revo Plus and 618c run EPOC R5 from the ROM file, with no NAND and no card. They have sound (the speaker and the buzzer, no microphone), infrared, the dock's serial port, a battery and a red charge light, and no backlight, Bluetooth, USB or Wi-Fi. Fast is the default engine, and Exact is there too. The speed setting works as on the other ARM devices. The screen doesn't rotate.

- Revo Plus: it has a Model setting, Revo Plus or Diamond Mako. The Mako has the US locale and key legends. A running machine takes a change at its next start; on the desktop it is in the Display panel too.
- 618c: it starts in Chinese. Switch input with Fn+R English, Fn+H Zhuyin and Fn+J Cangjie, or tap the A icon at the bottom right of the screen. Zhuyin and Cangjie type. Pinyin isn't checked.
- Desktop: the window draws the Revo with its icon bar and keyboard. Click the screen, the icons round it and the keys, or type. Esc is On and wakes it, Backspace and Delete are Del, Alt is Fn and Menu or F1 is Menu. Ctrl shortcuts go to the Revo.
- Android: tap the screen and icons, or type on the phone's keyboard or an attached one. The letters, digits and the Revo's symbols are typed, with Shift or Fn for the ones on shifted keys. Characters the Revo has no key for are dropped. The Show keyboard row draws the Revo's keyboard, on Linux too (Display panel and Edit settings).
- Beam, on Android, and Infrared on Linux: Off, Mobile phone, Printer or a connection. See [Mobile phone over infrared](#mobile-phone-over-infrared) and [Printing over infrared](#printing-over-infrared).
- Serial is the dock port: Off, Modem or a connection on Android, and on Linux also the endpoint choices.

Install, files and backup run over the PLP link on the dock port, so the Revo has to be running, its Remote link on (the default), and Serial left on Off. A job that fails leaves C: as it was.

- Install: Install on Linux and **Applications** on Android take a `.sis` file up to 16 MB. They read EPOC R5 `.sis` files with simple file lists. Ones with options, conditions or Unicode, and EPOC 6 ones, are refused. Files go to C:, and programs the `.sis` runs on install go last.
- Files: see [Files](#files). On C: you work with paths like `/Documents/Notes`.
- Back up…: in the Storage panel on Linux and the **C: drive** part of the Storage sheet on Android. Pick a folder. Frond closes the programs that have files open, copies every file on C: to it with a `backup.txt` and starts the programs again. Files still in use are listed in the message. On Android the backup goes in a new folder, named after the machine and the time, inside the one you pick.
- Restore…: pick a folder with a `backup.txt`. It asks first, then writes the files back and restarts the programs.
- Sync: see [Psion sync](#psion-sync).
- PLP link: Frond answers the Revo's link on the dock port itself, for Files, Install, Backup and Sync. plptools' `ncpd` and `plpftp` should work too with Serial on a PTY, but that isn't tried yet. Frond's own jobs and Serial can't use the port together.
- Online through an infrared phone: set Beam or Infrared to Mobile phone. In the Revo's Control panel turn smart dialling off in the dialling settings, dial any number from Email and Frond answers as a phone with a modem, with PPP to the network, as on the other devices.
- Online through the dock modem: turn the Revo's Remote link off first, since it uses the same port. In its Control panel, Modems, make a new modem with Connect via Serial and make it the current one, turn smart dialling off, set Serial to Modem, then dial any number. See [Dial-up modem](#dial-up-modem).
- Printing: Printer over infrared. Printer via PC isn't rendered yet.
- Battery: the battery setting moves the Revo's level, which shows after about 16 seconds. Level 0 on battery switches it off, and On wakes it again.

## Troubleshooting

- Gaps in sound on a PipeWire desktop: check that PipeWire's real-time threads get priority. `systemctl status rtkit-daemon` and `ps -eLo pid,tid,cls,rtprio,comm | grep -E 'pipewire|data-loop|frond'` show it.
- If `journalctl --user -u pipewire -u xdg-desktop-portal` reports `Could not get pidns`, tell PipeWire to use RTKit directly. Put `module.rt.args = { rtportal.enabled = false }` in `~/.config/pipewire/pipewire.conf.d/90-direct-rtkit.conf`, `~/.config/pipewire/pipewire-pulse.conf.d/90-direct-rtkit.conf` and `~/.config/pipewire/client.conf.d/90-direct-rtkit.conf`, then run `systemctl --user restart pipewire pipewire-pulse wireplumber`, which briefly interrupts audio in other apps. Remove the files and restart to undo it.
- Low-latency audio drops back to normal on starvation until the next reset. Use normal audio for projects that need a bigger queue.
- A full disk or a machine folder that can't be written: on a device with NAND the machine keeps running, the OS sees its writes to internal storage fail (an install says out of memory) and the Emulator log says "NAND: a write to the machine's NAND file failed". Free some space, then reset the Palm.
- A card that stops responding after an eject or sleep during writes: reset the device. The card image is intact.
- "This session is open in another Frond": close the other window, or it's still running.
- Diagnostics and logs for bug reports: Emulator log, and [performance.md](performance.md) for speed and audio traces.
