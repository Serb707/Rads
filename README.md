# Rads

(Called SerbiaWare Vibrance before. The settings folder, the registry key for tweaks and the helper folder keep that name, so
nothing is lost.)

A small native Windows app (C++, Win32, no dependencies) that makes games more vibrant, with
color profiles, a crosshair overlay, per-game configs and resolution switching.

`build.bat` builds `build\Rads.exe`. `package.bat` builds and copies the exe to the project
folder, the Desktop and a shareable zip.

## Is it safe?

Rads isn't malware, but some scanners do flag it (see the results below). You don't have to take our word for it: all of its own source code is in this repository, and `build.bat`
builds the app from it.

**What Rads doesn't do**

* It doesn't inject anything into games, and doesn't read or change their memory.
* It has no ads, accounts or tracking, and sends no data over the internet. Its only network connection is to its lights program on
  your own PC (127.0.0.1). It opens a website only when you press a button for one.
* The holo color reads the middle of the screen while it runs. Those pictures are never saved or sent.

**Why Windows or an antivirus may still warn you**

* **"Windows protected your PC"**: Rads isn't signed. A signing certificate costs money, and Windows warns about new unsigned programs.
* **One file with programs inside**: `Rads.exe` contains the [OpenRGB](https://openrgb.org) server for lights and a helper for fans, and
  unpacks them when you use those pages. Malware sometimes packs files too, so scanners can be suspicious of it.
* **Administrator permission**: only asked for by things that need it, like fan control, the FPS counter and some tweaks. You can say no.
* **A hardware driver**: fan control installs [PawnIO](https://pawnio.eu), a signed open-source driver. You never need it if you
  don't use fan control. Some anti-cheats object to drivers like this.
* **Windows settings**: starting with Windows and the tweaks change the registry. You choose each one, and the tweaks save the old
  values so you can undo them.

**VirusTotal results for version 1.0.0**

On December 31, 2026, 5 of 66 scanners flagged `Rads.exe` and 61 found nothing
([full report](https://www.virustotal.com/gui/file/bdda105af1865b13a875fb55048a54d79b6dca8dfd42814876732bb40a7dfd18)).

| Scanner | What it says |
|---|---|
| Microsoft | `Trojan:Win32/Wacatac.B!ml` |
| CrowdStrike Falcon | `Win/malicious_confidence_60% (D)` |
| SecureAge | `Malicious` |
| Tamiza | `ML:Win64/Generic.T5` |
| Trapmine | `Suspicious.low.ml.score` |

We believe these are false alarms. The names are general ones and don't point to a specific known virus, and several are marked "ml", for
machine learning: a guess from what the file looks like. A new, unsigned exe with other programs packed inside looks suspicious to that kind of check.
Three of the main programs packed inside have clean reports of their own: [OpenRGB](https://www.virustotal.com/gui/file/e26ae71162795a8abcfb90c05c1572a00ba06ca63b886aca57392a0138963b1e)
(0 of 57), the [PawnIO setup](https://www.virustotal.com/gui/file/1f519a22e47187f70a1379a48ca604981c4fcf694f4e65b734aaa74a9fba3032) (0 of 70) and
[LibreHardwareMonitorLib](https://www.virustotal.com/gui/file/6ebc194316536ba61af5be24508ad9fcbb2ecc685e716c12e787c79530f66bf0) (0 of 69).

Because Microsoft is one of the five, Microsoft Defender may block or remove Rads on your PC. If you aren't sure, don't turn your
antivirus off for it: read the source, build it yourself, or wait for a version that isn't flagged.

<img src="docs/virustotal-1.0.0.jpg" width="360" alt="VirusTotal: 5 of 66 scanners flagged Rads.exe"> <img src="docs/virustotal-1.0.0-warnings.jpg" width="360" alt="The five scanners and what they say">

**Check it yourself**

Each release lists the SHA-256 of its files. Compare it with your download:

```powershell
Get-FileHash .\Rads.exe
```

Then search for that SHA-256 on [VirusTotal](https://www.virustotal.com), or upload the file there. No scan can prove that a program is
safe, and a single warning doesn't prove that it isn't, so look at what the warning says.

Rads isn't approved by any game or anti-cheat maker. Using it online is your own decision.
## Color adjustments

| Setting | How it is applied | Works in exclusive fullscreen? |
|---|---|---|
| Brightness, Contrast, Gamma | GPU gamma ramp (per display) | Yes |
| Shadow boost (lifts dark areas only) | GPU gamma ramp | Yes |
| Color temperature, Red/Green/Blue gain | GPU gamma ramp | Yes |
| Digital vibrance | NVIDIA driver (Digital Vibrance) or AMD driver (Saturation); falls back to the software filter | Yes with a driver, otherwise no |
| Saturation, Hue shift | Windows color-matrix filter (all displays) | Windowed / borderless only |

Digital vibrance at 50% is neutral. On NVIDIA, 50–100% maps to the driver's range (the same as
the NVIDIA Control Panel); below 50% desaturates through the software filter.

## Pages

The menu has Home, Color, Overlay (Crosshair, FPS), Games (Configs, Resolution), Rust (Holosight, Graphics, Super zoom), Sound,
Hardware (Lights, Fans), Optimize (Speed, Look, Windhawk) and Settings (General, Look, Hotkeys). `Ctrl+K` searches everything,
and the whole window works with the keyboard. It opens on the page you left.

* **Home**: the big **Power** circle turns everything on or off: colors, crosshair
  and game configs. When on it stays on everywhere: on the desktop, in other programs, with the
  window closed to the tray, and even after you exit the app. Below it you pick the active color
  profile and get quick toggles for the crosshair, game configs and current resolution.
* **Color**: brightness, contrast, gamma, shadow boost, vibrance, saturation, hue, temperature and
  RGB gains for the selected profile, plus the profile list (right-click a profile to duplicate or
  delete it). Starter profiles: Competitive FPS, Vivid, Cinematic, Night (low blue).
* **FPS counter**: the frame rate (and 1% low, and a line of frame times) of the program in front, on any graphics card, from Windows' own frame
  events. Needs administrator permission, or membership of "Performance Log Users".
* **Rust > Graphics**: light, potato and ultra potato levels, written to Rust's `client.cfg` while Rust is closed.
  *My settings* restores the values from before the first change.
* **Rust > Super zoom** (`Zoom.cpp`): a circle in the middle of the screen that shows Rust 1.5 to 12 times bigger while you hold a key or mouse button
  (or press it once). The key, the zoom and the size of the circle can be changed. Windows draws the picture itself, live from the game's
  window, like the previews of the taskbar (a DWM thumbnail, from a function Microsoft doesn't document, because only that one can be cut into a circle), so there is no screen capture and nothing goes into the game. Needs borderless Rust. It only enlarges
  the finished picture, so strong zoom is blurry. Inside the circle the holo keeps Rust's own color, unless the whole screen's color is changed.
* **Crosshair**: five styles (cross, cross + dot, dot, circle, T), color, length, gap, thickness,
  dot size, outline and opacity, with a live preview, four ready-made ones and short codes to share (`RADS1-…`). It can be
  limited to games that have a config, and hidden while the right mouse button is held. In a game that has a config it sits in
  the middle of the game's window, otherwise in the middle of the screen.
* **Game configs**: add a game's `.exe` (browse, or pick it from running programs) and choose what
  changes while that game is focused: color profile, crosshair (default / on / off) and resolution.
  Everything switches back when you Alt-Tab out.
* **Resolution**: switch display modes (resolution + refresh rate), or try a custom/stretched one.
  A new mode must be confirmed within 15 seconds or it reverts by itself. The original colors and resolution are noted in the
  settings file, so they also come back after a crash.
* **Hardware ▸ Fans**: live RPM and an automatic/manual speed per fan, plus presets for all fans.
  Independent of Power, and off each time the app starts; chosen speeds are remembered.
  * Motherboard fans need administrator rights and the [PawnIO](https://pawnio.eu) driver. The first
    time, the app installs both its helper (in `%ProgramFiles%\SerbiaWare`) and PawnIO; Windows asks
    for permission then, and again each time fan control starts. To remove it, uninstall PawnIO in
    *Settings ▸ Apps* and delete that folder. Some anti-cheats object to hardware drivers.
  * The helper (`src\fans`, C#, uses LibreHardwareMonitorLib) is a separate process that only talks
    to the app that started it. Limits: 30% minimum, 60% for pumps, 50% without a temperature
    reading, and 100% from 86 °C (CPU or graphics card) until it is below 76 °C.
  * Fans return to automatic when fan control or the app closes, even if the app crashes. If the
    helper itself is killed, they keep their last speed until the PC restarts.
  * Radeon cards are controlled through ADLX, if their driver offers manual fan tuning.
* **Hardware ▸ Lights**: solid color, breathing, color cycle or rainbow for your PC's lights, with
  brightness, speed and a switch per device. Nothing to install: the server part of
  [OpenRGB](https://openrgb.org) 1.1 (unmodified, GPL) is packed inside the exe, unpacked once to
  `%LOCALAPPDATA%\SerbiaWare\RGB`, runs without a window only while RGB control is on, and closes
  with the app. It listens on this PC only (127.0.0.1:6742). If you run your own OpenRGB with its
  SDK server started, that one is used instead. Off by default. Fan hubs, coolers, strips, cases, mice, keyboards and headsets
  with a direct mode are animated live. Motherboards, RAM and graphics cards get one command per
  change and run their built-in effects, because some (ASRock Polychrome) write every update to
  flash memory.
  * **Fans on a motherboard ARGB header** are listed under the board. Set how many LEDs are on the
    header (fans chained together: add them up), otherwise they can stay dark.
  * RAM, graphics cards and older boards may need the PawnIO driver (installed by fan control) and
    this app running as administrator. **Help** in the tab covers this.
  * The engine files and their licenses are in `third_party\openrgb`, those for fans in
    `third_party\fans`. `build.bat` repacks them when they change.
  * Speaks SDK protocol 1 to 6, reconnects by itself, resends colors after sleep, and warns when
    other RGB software is running.
* **Rust**: **Change the holo** gives the holosight's reticle another color: black, white, pink, yellow, red, blue, cyan
  or green. Pick the same color as Rust's *Options ▸ Accessibility ▸ Holo Sight Colour* first. Needs borderless Rust.
  * **Only the holo** (`Holo.cpp`, `HoloCompute.cpp`, `HoloShader.cpp`): takes the finished picture of the middle of the screen from
    Windows (Desktop Duplication), swaps the reticle's color pixel by pixel on the graphics card and shows that round
    patch in a click-through window on top. Only the reticle and a small margin are drawn, the rest of the patch is clear, because a copy of the scenery is always a frame late. The color goes where the reticle is moving to, and the margin grows when it moves in jerks. No shape is looked for. Things in the same strong color right
    behind the sight change too. Windows 10 2004 or newer, SDR only. Recordings keep Rust's own color.
  * On Windows 11 the work runs on the graphics card's compute queue (`HoloCompute.cpp`), because a busy game holds up the normal one. Measured with
    Rust open on an RX 7600: 95% of the pictures were done within 1.6 ms instead of 7.6. Elsewhere the normal queue is used (`HoloShader.cpp`).
    Its thread runs in Windows' class for display work, so a busy processor doesn't hold it up either.
    Our picture is still one screen refresh behind the game, and Windows itself is slower when the card is full, so an FPS limit in Rust helps.
  * With that switch off, `ColorEngine::SetHolo` adds a matrix to the full-screen Windows color filter instead. Nothing
    is drawn or read then, but everything in the reticle's color changes.
  * Either runs only while Power is on and Rust (`rustclient.exe`) is in front, if you like only while the right mouse button is
    down. The page shows why it can't run, and what it costs per frame, measured on your PC.
    Nothing is injected into, read from or sent to the game. The ring finder and the neural network used before are kept
    in `tools/old-holo-finder` and `tools/old-holo-model`; the app doesn't use them.
* **Sound** (`Bass.cpp`): *Footsteps & headshots* or *Bass boost*, never both, because more bass lowers everything else by up
  to 20 dB, steps included. It works on the output Windows plays on, in one of two ways:
  * **Windows' own effects** (Windows 11, nothing to install): writes the user part of the output's effect settings
    (`IAudioSystemEffectsPropertyStore`), which Windows keeps per output. Footsteps & headshots is loudness equalization
    plus the bass cut; *Strength* sets the recovery (Light 3, Normal 2, Strong 1). Measured with made-up sounds for Strong: quiet
    steps +20 dB, a headshot right after a shot +12, gunfire -3. Your own values are saved first (`Sound before Rads.txt` in the settings
    folder) and put back by *Off*. When Windows switches to another output, the setting moves along and the old one is restored.
    Bass works in steps of 3 dB up to 21, because a higher number falls back to 6.
  * [Equalizer APO](https://sourceforge.net/projects/equalizerapo/), if it is attached to that output: filters in
    `SerbiaWare Bass.txt` with an include in `config.txt`. Off removes both. It only changes the tone, so quiet sounds don't come back faster after gunfire.
  * **Turn music and other programs down** (`Quiet.cpp`, off by default): while Rust or a game with a config is in front and the footsteps are on, other
    programs play at a quarter of their volume in Windows' mixer, except voice chats. The volumes from before are noted in
    `Volumes before Rads.txt` and put back afterwards, also after a crash.
* **Optimize**: Windows tweaks inspired by [WinUtil](https://github.com/ChrisTitusTech/winutil) (MIT).
  * **Speed** and **Look** are switches for gaming, privacy, taskbar and Explorer settings.
    The values that were there before are saved under `Software\SerbiaWare\Tweaks` in the registry,
    so switching one off restores them. Machine-wide ones ask for administrator permission. There are
    also buttons to undo everything, for a restore point, and for deleting temp files whose dates are all over two days old. WinUtil's
    riskier tweaks (removing Edge or OneDrive, BitLocker, Defender, IPv6) are left out.
  * **Windhawk** is a guide to [Windhawk](https://windhawk.net), a separate free program for changing the taskbar,
    Start menu and more, with buttons that open it or its website. The app doesn't include, install or control it.
* **Settings**: *General* (start with Windows, display selection, gamma-range unlock, reset, settings folder, export and import),
  *Look* (three themes: Rads, Reactor and Hazmat, the animations and the startup sound) and *Hotkeys*. A theme is one line in
  `src\Themes.h`. Animations follow only Rads' own switch, not Windows' *Animation effects*.

After a full **Exit** with Power on, the gamma-ramp settings and driver vibrance stay applied.
The software filter (saturation, hue, and vibrance without a driver API), the crosshair and game
configs need the app running, so keep it in the tray, ideally with **Start with Windows** on.
Everything is saved in `%APPDATA%\SerbiaWare\profiles.ini`.

## No injection

Windhawk, which the Optimize tab explains, is a separate program that does load into other programs.

This app itself injects nothing into, and reads nothing from, any game. It only checks which program is in
front and then uses standard Windows features: the GPU gamma ramp, the Windows color filter, the
NVIDIA/AMD driver color APIs, `ChangeDisplaySettings` for resolutions, and a separate topmost,
click-through window for the crosshair. Because the crosshair is its own window, it shows over
windowed and borderless games but not over exclusive fullscreen.

**Stretch to fill** (Games ▸ Resolution, on by default) makes lower resolutions fill the whole screen
with no black bars, using the GPU's own scaling (the Windows display-configuration "stretched"
setting), keeping your native refresh rate. Your normal resolution comes back when it reverts.
Only resolutions your driver lists can be used; to add one (for example 1440×1080), create it
first in AMD Software (*Display ▸ Custom Resolutions*) or NVIDIA Control Panel.

## Hotkeys

These can be changed or turned off under *Settings ▸ Hotkeys*.

* `Ctrl+Alt+V`: power on / off
* `Ctrl+Alt+X`: crosshair on / off
* `Ctrl+Alt+F`: FPS counter on / off
* `Ctrl+Alt+1` … `9`: force color profile 1–9 until you switch to another program

Super zoom has its own key, on its page. It is only looked at while Rust is in front, and Rust gets it too.

Closing the window keeps the app in the tray. Use **Settings ▸ Exit** or the tray icon's **Exit** to quit.

## Building

Needs Visual Studio 2022 or newer with the **Desktop development with C++** workload.

```
build.bat
```

The output is `build\Rads.exe`, a single statically linked x64 executable.

To share it, run `package.bat`. It builds, then puts `Rads.exe` and
`Rads.zip` (the exe plus a short *Read me.txt*) on your Desktop and in `dist\`.
The exe needs nothing installed besides Windows 10/11 (64-bit).
You can also build with CMake (`CMakeLists.txt` is included).

## Notes

* **Strong settings rejected?** Windows limits how far gamma ramps may move. Use
  *Settings ▸ Fix colors ▸ allow stronger colors* (sets `GdiIcmGammaRange = 256`, needs admin and a sign-out).
* **HDR on:** Windows ignores gamma ramps in HDR mode. Vibrance and the saturation filter still work.
* **AMD:** vibrance uses ADLX (`amdadlx64.dll`, current drivers) and falls back to the older ADL.
  If Settings says "software filter" on an AMD card, update the graphics driver: when two AMD
  GPUs have drivers of different ages, the driver libraries may not see the older one's displays.
  If vibrance changes nothing, turn on *Display ▸ Custom Color* in AMD Software.
* Some games reset the gamma ramp on launch; the app re-applies it every 2 seconds.
* Anti-cheat: the app does not touch game processes. It only reads the name of the
  foreground program and changes display/driver color settings.
