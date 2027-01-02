# Phosphor: developer notes

How Phosphor works inside, how to build it and how it is tested. For using Phosphor, see the [README](../README.md).


Phosphor adds CRT scanlines and a phosphor mask inside the games you choose, with a hotkey to toggle it.
It runs separately from Flatline. Flatline only reads a small status block, so its frame-time readings stay honest.

Version 0.8 ("Real CRTs"): a two-pass filter that reads the game on the console's own pixel and line grid, CRT model
presets (Sony PVM, Sony BVM, Trinitron TV, home TV, arcade monitor), aperture grille, slot and dot masks in 2 to 6 pixel
sizes, cable looks (RGB, component, S-Video, composite, RF) with ringing, tube gamma, white point, phosphor colors (modern, US, Japanese NTSC-J at 9300 K since 0.24, European),
glow, 4:3 picture shape and even line scaling. Version 0.14 adds the tube and bezel, all off until switched on:
spherical or flat-top (cylindrical) screen curve, color fringing toward the corners, and a bezel (Home TV, PVM,
Slim, Rounded) that reflects the picture, with an option to fill a 4:3 game's side bars. CRT models set these only when
"Tube and bezel" is on. Earlier: profiles per game, custom in-game shortcuts, tray, resizable
window, self-recovering filter.
Version 0.16 adds optional video players (Options > "Videos tab", off by default): a Videos tab lists
players (VLC, mpv, MPC and others) that get the filter the same way games do, with one shared video look
(`phosphor.ini [video]`, list in `players.txt`), and the Auto picture shape, which finds black bars around the picture.
Version 0.17 adds Export for mpv (Videos tab): the video look as an mpv user shader, so mpv draws it with nothing
loaded into the player, and suggests known players that were already open when Phosphor started.
Presets (CRT filter > Browse all) save the look shown as a small shareable `.phosphor` text file in `Presets` (next to
`Profiles`), and import presets from a file, the clipboard or a file dropped on the window. The format, its validation
and canonical form are described in [`src/common/preset.h`](../src/common/preset.h). Phosphor's own presets are built
into the app since 0.58 and change only with an app update; files that 0.21 to 0.57 downloaded to `Presets\Downloaded`
are handled as [`src/common/library.h`](../src/common/library.h) says. Version 0.58 also gives each game up to three
profiles and replaced the About tab with a Shortcuts tab (About is in Options).
- Direct3D 12, 11, 10, 9, OpenGL and Vulkan games, 64-bit and 32-bit. SDR only.
- `Phosphor.exe` is the app: it finds the running game, switches Phosphor on per game, and changes settings live.
- Nothing is copied into game folders, and programs that aren't on the list never load the filter.

## How it works

- `phosphor_layer.dll` is a Vulkan layer. The app writes a Vulkan loader settings file (`vk_loader_settings.json`, registered under `HKCU\SOFTWARE\Khronos\Vulkan\LoaderSettings`) whose `app_keys` list the exe paths of the chosen games. The loader adds the layer to those games only, however they are started, and leaves every other layer as it was. 32-bit games get `phosphor_layer32.dll`: the file lists both under one name, and the loader skips the one whose `library_arch` isn't the game's.
- The app finds the running game when it opens or comes to the front, when another window comes to the front (again 1, 2, 4 and more seconds later while that program is still starting), and when the layer in a game posts a message (on start, once a second, after a hotkey).
- Settings changes go to running games through a shared-memory control block ([control.h](../src/common/control.h)); the layer reads one counter per present.
- Quitting the app switches the filter off live: the layer sees `guiWindow` cleared (checked every present) or the window gone (IsWindow once a second, for a crash), and restores the filter when the app opens again.
- On every present, the layer:
  1. copies the finished frame,
  2. runs the signal pass (`src/shaders/signal.frag`) over it into a small signal texture on the original grid, then
     the CRT pass (`src/shaders/crt.frag`) from that texture into the same swapchain image,
  3. hands it on to be presented.
- Direct3D 12 games (`phosphor_dx.dll`): Direct3D has no loader for layers, so when the app sees a listed game
  (it comes to the front, the app opens, or the user switches it on) it loads `phosphor_dx.dll` into that game with
  `LoadLibraryW` on a remote thread, the way overlays and frame limiters do. Never for games with anti-cheat, never for
  Vulkan games (they have the layer). The module hooks DXGI `Present`/`Present1` (MinHook) and, on each present of a
  Direct3D 12 swap chain, records copy + CRT pass on the game's own queue ahead of the present. The back buffer is
  borrowed for one frame at a time, so `ResizeBuffers` works unchanged. The queue is the one the swap chain was made
  with (creation hooks), or for swap chains made before the module loaded, the game's last direct queue. The same
  `crt.frag` is translated to HLSL at build time (spirv-cross) and compiled in the game by `d3dcompiler_47.dll`.
  FP16 (scRGB) and HDR10 swap chains pass through untouched. Switching on needs no restart; the app must be open.
- HDR output (0.25 Direct3D 11, 0.27 Direct3D 12; `src/dx/hdr_output.cpp`): with the game's
  `hdr_output` on, a flip-model 8-bit swap chain is made `R16G16B16A16_FLOAT` + scRGB at its next `ResizeBuffers` /
  `ResizeBuffers1` (or creation). The game draws into typeless 8-bit stand-ins returned by `GetBuffer` (one for
  Direct3D 11, one per back buffer for 12, made in PRESENT; typed `GetDesc` through hooked texture/resource
  `GetDesc`, typed views for null or typeless view descs); the CRT pass reads them and writes scRGB with paper white from Windows' SDR content
  brightness and headroom from the display's peak (`rt::ApplyHdrOutput`, gamma 2.2 decode). With the filter off a
  pass-through draws it unfiltered. Skipped for Flatline-converted chains (its private-data key), RenoDX, Luma,
  Special K, the AutoHDR add-on, the Vulkan layer, and displays without Windows HDR.
- HDR output in Vulkan (0.55, Experimental; `src/layer/phosphor_layer.cpp`): the layer adds `VK_EXT_swapchain_colorspace` when
  the game makes its instance with the switch on, and leaves the HDR formats out of the lists the game reads. The
  swapchain is made `R16G16B16A16_SFLOAT` + scRGB; the game gets stand-in images in the format it asked for, and each
  present draws from its stand-in into the real image (`src/shaders/passthrough.frag` with the filter off). To switch while the
  game runs, the layer answers a present with `VK_SUBOPTIMAL_KHR`, at most three times: the game then makes a new
  swapchain. If an HDR frame can't be drawn, the present answers `VK_ERROR_OUT_OF_DATE_KHR` and the game stays SDR.
  `src/dx/hdr_display.cpp` (screen, brightness, other HDR tools) is shared with Direct3D.
- HDR through the screen copy (0.55, Experimental; `src/screen/phosphor_screen.cpp`): Direct3D 9, Direct3D 10 and OpenGL
  can't present HDR themselves, so with `hdr_game` 3 Phosphor.exe loads nothing into the game and names it to
  phosphor_screen.exe. The copy is taken in FP16, where SDR white sits at Windows' SDR brightness; `SdrPicture` turns it
  back into the game's 8-bit picture, and the pass draws into an FP16 (scRGB) swap chain. The log line after 10 s has
  the average time from Windows' picture to the filtered one.
- Flatline's motion clarity (`OnPresent` in `src/dx/phosphor_dx.cpp`): Flatline shows the game in a Direct3D 11 window of
  its own (class `FlatlineMotionPresenter`), and the filter must be drawn once in what you see. During the present of a
  Direct3D 11 or 12 game, Phosphor attaches the picture without the filter to the game's swap chain. Flatline's
  steady motion copies that one and sets a mark on its own swap chain, and Phosphor filters a marked window. Without the
  mark (black frames, CRT beam, an older Flatline), Phosphor tells by who called the present whether the copy has the
  filter already (`NoteForFlatline`). Both keys are in `src/dx/shared.cpp` and agreed with Flatline: change them only together.
- Flatline's window in a Vulkan game: Flatline copies the picture before the layer filters it and sets the mark. The
  layer sees the window and loads `phosphor_dx.dll` from its own folder, which then filters only that window, with the
  layer's settings (`PhosphorLayerFilter`). SDR only.
- Direct3D 11 and 10 games (same module, `src/dx/d3d11.cpp`, `src/dx/d3d10.cpp`): the same DXGI `Present` hooks.
  The pass runs on the game's immediate context just before the present: it copies the back buffer (resolving it
  when multisampled) and draws `crt.frag` (spirv-cross HLSL at shader model 4.0) over it. Every piece of pipeline
  state the pass touches is read first and put back afterward. Devices at Direct3D 9-class feature levels pass through.
- OpenGL games (same module, `src/dx/opengl.cpp`): `wglSwapBuffers` and `wglSwapLayerBuffers` are hooked (Windows'
  `SwapBuffers` goes through them). The pass runs in an OpenGL context of Phosphor's own that shares objects with
  the game's, so the game's context state is never touched. GPU fences order the two: the pass waits for the game's
  frame, the swap waits for the pass; neither stalls the CPU. `crt.frag` is translated to GLSL 3.30 at build time.
  Floating-point (HDR) pixel formats pass through. Some drivers present OpenGL through DXGI underneath; that
  swap chain is then left alone, so the picture is never filtered twice.
- Direct3D 9 and 9Ex games (same module, `src/dx/d3d9.cpp`): `IDirect3DDevice9::Present`, `PresentEx` and
  `IDirect3DSwapChain9::Present` are hooked. The pass copies the back buffer with `StretchRect` (which also resolves
  multisampling) and draws the shader in a scene of its own. The game's state is captured in a state block, plus the
  render targets and depth buffer, and put back. Direct3D 9 needs two extras: `Reset`/`ResetEx` fail while video
  memory objects exist, so Phosphor frees its own before them; and every object holds its device, so
  `IDirect3DDevice9::Release` is hooked and Phosphor lets go when only its own references are left. The shaders are
  hand-written shader model 3.0 ports of `signal.frag` and `crt.frag` without loops, branches or integers. `signal.frag` is
  too long for one, so `grid_sm3.hlsl` first makes a texture with one texel per original dot (four passes with dither
  blending, else one), and `signal_sm3.hlsl` applies the cable to it with each dot's share worked out by
  `src/dx/signal_taps.h`; `crt_sm3.hlsl` is the CRT pass. `sm3check` counts the instruction slots on Windows: a
  Direct3D 9 card has to run 512, and cards since Direct3D 10 run far more, which some CRT variants need; the on/off settings are `#define`s and each combination is
  compiled once, when first needed. A variant the computer's compiler can't fit into shader model 3.0 (more than 224
  constant registers or too long) falls back to a simpler one (fewer places read per dot, no dither blending, no real composite, no glow or blur). 8-bit
  formats decode and encode sRGB in hardware.
- 32-bit games get `phosphor_dx32.dll`, the same module built for 32-bit. A 64-bit program can't start a 32-bit
  module in another process itself, so the app runs `phosphor_load32.exe <pid> <dll>`, a small 32-bit helper that
  does the same `LoadLibraryW` remote thread and returns 0 or a Windows error code.
- The module never links a graphics API: it waits for the game to load `d3d12.dll`, `d3d11.dll`, `d3d10.dll`,
  `d3d9.dll` or `opengl32.dll` (a loader notification, no polling), then hooks that API only.
- Not supported: DirectX 8 and older, DirectDraw and Glide. A wrapper turns those into an API Phosphor filters:
  DXVK 2.4+ (DirectX 8-11 to Vulkan), dgVoodoo2 (DirectX 1-8, DirectDraw and Glide to DirectX 11) or d3d8to9
  (DirectX 8 to 9). The app spots `d3d8.dll`/`ddraw.dll` and says so, unless the DLL comes from outside Windows'
  folder (a wrapper is in place).
- DXVK: games on DXVK load `vulkan-1.dll`, so the Vulkan layer filters them. A 32-bit one that is already running gets
  `phosphor_dx32.dll`, which hooks DXVK's own `d3d9.dll`/`d3d11.dll`/`dxgi.dll` like Windows' ones. If the layer
  turns up in a process (`phosphor_layer.dll` loaded), the module's passes stand aside, so a picture is never
  filtered twice.
- The filter runs in two passes, in linear light:
  1. Signal pass (`signal.frag`), drawn at the original grid (for example 320 x 240) into a half-float signal
     texture (1728 x 768 at most, enough for 480 lines across a 32:9 screen; 1280 wide with Real composite): each cell is the average of the part of the frame it covers (up to 4 x 4 bilinear
     taps), so a 3D game rendered at 4K is read back on its real line and pixel grid. The cell is gamma-encoded and
     split into luma and chroma (YIQ); both are band-limited like the chosen cable (RGB, component, S-Video,
     composite or RF), with optional ringing, an RF ghost and noise. "Video levels: Limited" first stretches 16-235 to
     full range. The black level (`black_level`, the TV's brightness knob, 0 to 0.1) lifts the signal before it is
     decoded with the tube's gamma and a 3 x 3 color matrix (phosphor primaries, white point, saturation).
  2. CRT pass (`crt.frag`), drawn at the screen's resolution: each line is an energy-conserving beam whose width
     follows brightness; along the line every source pixel is a round Gaussian spot of the same width integrated over
     the pixel (4 taps), so edges are crisp without blocks and bright pixels bloom sideways (pixel art: a 60 % spot); an aperture grille, slot mask or dot mask on whole screen pixels redistributes light rather
     than removing it (strength limited per color channel where that channel would clip, so a bright red keeps the mask
     in its green and blue stripes, unless "In highlights" keeps it at full strength); glow spreads light
     inside the glass; the screen curve bulges the picture and rounds its corners (a soft one-pixel edge), spherical
     or cylindrical (Trinitron: the sides stay straight), with the beam integrated over each pixel's real line step so
     squeezed lines near the edges don't alias; corner misconvergence draws red and blue a little off green toward the
     corners (the beam is drawn three times, so it costs more GPU time); a soft roll-off eases highlights into white instead of clipping, and does nothing when nothing
     can pass white. Last, a static triangular dither of one output step (8-bit or 10-bit, fading to nothing at black
     and white) breaks up banding in dark gradients; Direct3D 9 dithers only where its shader encodes sRGB itself.
- Real composite (0.26; `exp.composite` 1..3, Signal page for the composite and RF cables):
  `signal.frag` `compositeYiq` models the cable as a 3.58 MHz subcarrier, 170.7 cycles across a 4:3 console picture,
  with each source pixel held for its width: Y + I cos + Q sin. It decodes like a TV: luma integrated exactly over one
  carrier cycle (a notch, so 1-pixel dithering blends), chroma demodulated with a Gaussian about two cycles wide,
  sampled eight times a cycle. Luma near the carrier reads as color (rainbows), and chroma edges leave carrier in luma
  (dot crawl). The phase moves half a cycle per line and frame (most consoles), a third (NES and SNES), or not at all
  (Mega Drive). `CompositeDecode` (`src/common/look.cpp`) is the CPU copy for the sample picture and the unit tests.
  Direct3D 9: `signal_taps.h`.
- Dither blending (0.53; `dither_blend`, Signal page, per game, not in presets): `signal.frag` `blendedLight`, before the
  cable. It reads the middle of the cells around a dot and looks for dots that alternate between its color and a
  neighbor's: a checkerboard with 5 to 9 complete 2 x 2 squares joined to the dot (fading in), or columns 9 to 16 lines
  tall and at least six dots wide, which text and double borders don't reach. A dot that qualifies goes halfway to the
  neighbors of the other color in linear light, so the average stays. It needs the game's exact grid, so
  `ResolutionChoices` has the common console sizes. `composite` + 4 carries the switch (the push constants are full).
  `BlendDither` (`src/common/look.cpp`) is the CPU copy for the sample picture and the unit tests. Direct3D 9:
  `grid_sm3.hlsl`.
- Vertical game (`vertical_game`, per game): `MakeParams` works on the frame turned on its side (width and height
  swapped, the Auto shape's rectangle too), and both passes read their coordinates swapped (`.yx`), so the scanlines
  run top to bottom like an arcade monitor mounted on its side. The picture itself is not rotated.
- Bezel (`bezel`, `bezel_size`, `bezel_reflection`, `bezel_glow`, `bezel_extended` in `phosphor.ini`): `MakeParams`
  (`src/layer/runtime.cpp`) shrinks the picture around its center until a frame of the style's width (8.5 % of the
  picture height for Home TV, 5 % PVM, 3 % Slim, 10 % Rounded, times the width setting) fits on screen, so its size
  follows the picture shape setting, not the game's resolution. `crt.frag` draws it procedurally (no images): dark
  plastic, a glossy bevel that mirrors the picture's edge (blurred from the small signal texture, more the farther out),
  dimmer corners with a thin mitre line, the edge glow on the border inside it, and an outer rim. "Fill side bars"
  drops the outer edge so the plastic and a fading reflection reach the screen's edges. It moves with the OLED pixel
  shift. Direct3D 9 compiles it as its own variant (`BEZEL`), dropped first, after misconvergence and glow, when a
  computer's compiler can't fit it.
- OLED pixel shift (Options, `phosphor.ini` `[app] oled_care`, on by default): every game moves the picture one whole pixel a
  minute along a 4 x 4 path (-2..+1 pixels each way), and the mask starts at the picture's top-left pixel, so scanline
  gaps and mask stripes don't always land on the same OLED pixels. Whole pixels only: no blur, no brightness change.
- Direct3D 9: a shader variant that needs more than 32 temporary or 224 constant registers on this computer's
  compiler (Wine's) counts as not compiled, and the next simpler one is used.
- Video players (0.16): the app treats a listed player like a listed game (the module for Direct3D and OpenGL, the
  loader's `app_keys` for Vulkan) while `[app] videos=1` and `video_players` isn't 0, but never shows it as the game.
  In the player, `LoadSettings` reads `[video]` over `VideoFactorySettings()` and the app sends live changes with the
  control block's exe set to `video`. Known players (`kKnownPlayers` in `src/app/app.cpp`) are never taken for games.
- Export for mpv (0.17, `src/common/mpv_shader.cpp`): `signal.frag` and `crt.frag`, as GLSL from spirv-cross, become
  two `//!HOOK MAIN` passes. The first saves the signal at the line grid (`PHOSPHOR_SIGNAL`, height = video lines), the
  second draws the tube at the window size that keeps the video's shape. The uniform block becomes a struct the hook
  fills with the settings (`MakeParams`' math, done once at export). Limits: the shape uses the video's stored pixels,
  so anamorphic video is scaled once more by mpv after the tube pass; no OLED pixel shift.
- Auto picture shape (`picture_shape = 3`): every 4th present, 8 one-pixel columns and rows of the frame copy are read
  back asynchronously (Direct3D 11 staging ring, Direct3D 9 render-target data with an event query, OpenGL pixel buffer
  with a fence, Vulkan buffer copy read after the frame's fence). `BarFinder` (`src/layer/runtime.cpp`) looks for even
  black bars on both sides and needs 2 probes to grow and 6 to shrink the picture. Direct3D 12 and 10 keep the whole
  frame.
- Stretch to 4:3 (`picture_shape = 4`, 0.43): the same bar finder; `MakeParamsFor` then keeps the picture's height and
  draws it 4:3 (both smaller if that is wider than the frame). Only for pictures from 1:1 to 1.74:1, so a widescreen or
  vertical game, or a frame whose bars aren't found yet, is left alone. The lines still come from the game's own shape.
- DirectX 8 and older (0.43, Experimental, `exp.old_games`): for a listed game that uses only DirectDraw or Direct3D 8 and older
  (`OldGameCopy`), the app loads no module and gives phosphor_screen.exe the game's process id (`--game`, then
  `kMsgScreenGame`). `rt::ActFor` makes it use the game's settings, status block and shortcuts, so the card and the
  settings pages work as for any game. It needs the game to cover the screen.
- Hold to compare (Ctrl+F6, 0.43): `Enabled()` is false while the keys are held and the game has the focus. The on/off
  state, the status block and the app don't change, so nothing is saved.
- CRT models set every look value at once (`ApplyModel` in `src/common/settings.cpp`); changing any of them switches
  the model to Custom.
- 480i (0.45, Experimental, `interlaced`): `FieldClock` in `src/layer/runtime.cpp` picks this frame's field once per present, about 60 fields a second.
  The grid is then one field, half the lines, moved a quarter of a line up or down in both passes (`fieldShift`). The
  Experimental zip has its own `phosphor_layer.dll` for it. The screen copy and the mpv export always draw every line.
- Resolution (0.23, `ResolutionChoices` in `src/common/settings.cpp`): TV line counts, then PC modes that also fix the
  width (`source_width`) so pixel art lands on the real grid: VGA 320 x 200 is 400 lines of 320 pixels (a VGA monitor
  draws each line twice), EGA 640 x 350, PC-98 640 x 400, PC-88 640 x 200. Custom (0.52, `ApplyCustomResolution`) takes
  any size the signal texture holds. Picking the PC monitor model for a game on a
  TV count moves it to VGA and pixel art, and a TV model moves a game on a PC mode back to 240p, in the same undoable step.
- Find (0.54): the app writes a question into the control block (`AskLines`), `PollFind` in `src/layer/runtime.cpp` takes
  24 of the black-bar probes with moving columns and rows, and `src/layer/line_finder.cpp` lays every line count over them
  as a grid: the smallest one that holds nearly all changes in the picture wins (0.57). It says 0 lines rather than guess.
  The width comes the same way, and is given only when the picture's shape makes it another one. Don't round a line's first
  row one way only: graphics cards take the nearest row, other games round up or down.
- Auto (0.57, Experimental, `auto_lines`): `LineTracker` gets the same probes all the time. It keeps its grid while the
  picture fits it, and takes another after 3 looks in a row agree (8 for half or a third of the lines, which always fit too).
  `MakeParams` puts the filter's lines on that grid, and the status block tells the app the lines. `source_lines` stays what
  the person set. A new size of the window starts over.
- Open settings (0.54): the game first lets Phosphor take the foreground (`AllowSetForegroundWindow`), as only the
  program in front may, then posts `kEventSettings`. On Linux it raises a counter in the game's file. A cleared shortcut
  is `none` in `phosphor.ini`; 0 in the control block.
- More and fewer lines (0.56): the game counts the steps (`KeyRepeat`) and posts them with `kEventLines`; the app changes and
  saves the lines, as with the preset shortcuts, so two presses in a row never overwrite each other. The number comes from
  `crt.frag` (`src/shaders/digits.h`), in full screen too; Direct3D 9 clears the same rectangles in black and white, because its shader
  has no room for it.
- The CRT model card's sample picture (0.18, `src/common/sample.cpp`) is drawn on the CPU with the same math as
  `signal.frag` and `crt.frag` (no curve, misconvergence or bezel), at the screen's real pixels per game line. Each
  look is drawn once (about 10 ms) and kept, at most 8, so painting only copies pixels; they are freed when the window
  is minimized. The tube color matrix comes from `src/common/look.cpp`, shared with the game side.

## Portable and standard

Phosphor is portable by default: the first start asks, and Portable keeps everything in a `Data` folder next to
`Phosphor.exe`. The only thing written outside is the Vulkan loader settings value under
`HKCU\SOFTWARE\Khronos\Vulkan\LoaderSettings`, registered while the app is open and removed when it closes (also
when Windows signs out or shuts down, `WM_ENDSESSION`), so deleting the folder leaves nothing behind. Standard keeps
settings in `%LOCALAPPDATA%\Phosphor` and adds an entry to Windows' Apps list.

The filter runs only while the app is open, in both modes. A Vulkan game that loads the layer with the app closed (a
registration left by a crash or by Phosphor 0.12 and older) starts with the filter waiting, logs
"Filter waiting: Phosphor isn't running", and switches it on when the app opens. 0.31 removed the opt-in "Filter after
Phosphor quits" (it kept a registry value after the app ended); the app deletes its old `[app] filter_when_closed`
value. The automated tests run games without the app through `[app] test.filter_without_app = 1`.
Direct3D and OpenGL games always need the app, since it starts their filter. Every module finds the
data folder from its own file's location (`AppFolder()` in `src/common/settings.cpp`). An optional backup copy of
`phosphor.ini`, `games.txt`, the profiles and presets is mirrored to a folder outside (default `%APPDATA%\Phosphor Settings`,
or `Phosphor Settings` in a folder the person picks) on every save, and the first start offers it back.
Files that a power cut left blank never go into the copy; `RepairFromBackup` (`src/app/install.cpp`) brings them back from it at start. A copy the
person doesn't want back is renamed to `Phosphor Settings (old)`, never overwritten.
Mirroring never deletes. What the person deletes in Phosphor goes from the copy through `ForgetInBackup`; comparing folders would
empty the copy when the profiles drive isn't connected. `OwnFiles` tells Phosphor's `.ini` files from others by their content. Uninstall (button, `--uninstall`, or the Apps list) asks whether to keep settings, then
removes the registry values, the data folder and Phosphor's own files only (never other files in its folder).

## Text size and window size

Options > Appearance > **Text size** (70%, 85%, 100%, 125%, 150%: a slider that snaps to these five, 100% in the middle; 175% and 200% saved by 0.33 open as 150%) sets the size of all of Phosphor's text and its window;
100% is the Windows 11 type ramp: body 14 px Regular, Semibold never below 14 px, captions 12 px Regular, headings 16-20 px Semibold (Segoe UI Variable Text if installed, else Segoe UI). Layout is drawn for 12 px text and scaled by 14/12 (`kUiBase`). Dragging the window's edge or the grip in its
bottom-right corner scales everything until Phosphor closes; it always opens at the text size, centered. **Reset size** (Options > Appearance, under Text size) puts it back to that size at once. When the text
size makes the page taller than the screen (for example 125% and up on a 4K screen at 300% scaling), the page scrolls
under the tab strip: mouse wheel, the thin scroll bar at the right edge, or Page Up and Page Down. The version number
is in the title bar. `tests/textsize_test.sh` checks this under Wine at 300%.

## Theme, About and updates

Dark is the default; Light and Match Windows (follows `AppsUseLightTheme` and `WM_SETTINGCHANGE`) are on the Options
tab. Options > About has the version, links, the Ko-fi button, credits, the update channel and the daily check's switch. "Check for updates" is on the Games tab and turns blue only when there is a newer version. A check reads
`latest.json` (`version`, `notes`, `zip`, `sha256`) from the `builds` branch through GitHub's contents API with WinHTTP,
then downloads `Phosphor-<version>-portable.zip`, verifies its SHA-256, unpacks it with a built-in zip reader into
`Data\update\new`, backs up the settings, swaps the files (old ones renamed `*.old`, rolled back on failure) and starts
the new exe with `/updated <pid>`, which cleans up. The repository is public, so no account or token is sent; a token
left in `Data\update.ini` by a build from before the public release (`Token=`, `TokenEnc=`) is removed on the next
check. The API allows 60 requests an hour per internet address; when it answers 403 or 429, that check or
download goes on from `raw.githubusercontent.com`, which can be about 5 minutes behind. `tests/update_test.sh` runs the whole flow under Wine against a local
stand-in server.

Update channels (app rules, "Update channels"): About has "Update channel: Stable / Experimental", saved as
`Channel=experimental` in `Data\update.ini`. Experimental reads
`latest-experimental.json` instead of `latest.json`, and switching channel offers the other channel's build whatever its
version, so going back to Stable works at the same or a lower version. The Experimental build is the same source with
`-DPHOSPHOR_EXPERIMENTAL` (`./build.sh experimental`, after the Windows build): `kExperimentalBuild` turns on the
features listed in [EXPERIMENTAL.md](../EXPERIMENTAL.md), and the title bar and About say "Experimental". With features listed
there, each publish puts both zips and both json files on the `builds` branch; with none, `build.sh experimental` refuses and
only the Stable files are published.

Publishing: merging a new version into main is the publish. The "Publish a new version" job in `.github/workflows/ci.yml`
puts that build's zips, json files on the `builds` branch, then creates the GitHub release `v<version>`
with the zips, `SHA256SUMS.txt` and the notes from `docs/CHANGES.md` (`tools/release-files.sh`, `tools/publish.sh`). An
"Experimental only" version becomes a pre-release. If the job fails, "Re-run failed jobs" finishes it.

## Linux version

Each Stable version has it as a preview: `latest-linux.json` and its `.tar.xz` go out with the Windows files. Notes for players: `docs/README-linux.txt`.

- The filter is the same Vulkan layer. Proton and Wine draw through the system's Vulkan loader, so a native layer
  filters Windows games too. `phosphor --opengl` runs OpenGL games on Mesa's Zink, which draws through Vulkan.
- `src/linux/launcher.cpp` puts the folder's `share` first in `XDG_DATA_DIRS` and sets `PHOSPHOR_ENABLE`. Every
  Vulkan loader looks there, and Steam's container copies layers it finds there (steam-runtime-tools,
  `_srt_load_vulkan_layers`). `VK_ADD_IMPLICIT_LAYER_PATH` would need loader 1.3.296. Nothing is installed.
- `src/linux/keys.cpp` reads the shortcuts over its own X11 connection, or as a second keyboard on the game's Wayland
  connection. It uses libxcb because Xlib's default error handler ends the game. Keys go by their position on a US keyboard.
- `src/linux/game_info.cpp` finds the game's name (in Wine, `/proc/self/exe` is Wine) and anti-cheat near it.
- `src/linux/link.cpp`: the settings window and running games talk through mapped files in `Data/Running`. A game keeps
  its file locked, so an unlocked one is from a game that ended.
- `src/linux/store.cpp` reads and writes the window's files: `phosphor.ini`, `Profiles`, `games.txt`.
- `src/linux/window/` is the settings window, in Qt 6 Widgets without moc: `window.cpp` draws each tab from what
  `src/linux/editor.cpp` holds and draws it again after a change, `widgets.cpp` has the colors and the controls,
  `github.cpp` the update check. The launcher opens it when it's started without a game.
- `tools/linux/build-qt.sh` builds Qt from its own source on Debian 12 (about 10 minutes; CI keeps the result) and
  `tools/linux/add-window.sh` puts the window and the parts of Qt it needs in the download.
- Uninstall deletes only the files in `window/files.txt`, which `build.sh` writes: the folder may hold other things.
- `src/linux/glibc_compat.cpp` and a check in `build.sh` keep the files working on glibc 2.35 and newer.
- Untested: Steam, Proton, DXVK, gamescope, real graphics cards.

## Build

```
./build.sh windows   # dist/Phosphor-<version>-portable.zip and dist/latest.json, cross-compiled with MinGW-w64
./build.sh linux     # dist/Phosphor-<version>-linux.tar.xz (64- and 32-bit filter, launcher), also used by vkcube_test.
                     # The settings window is in it when Qt is in build/qt or $PHOSPHOR_QT (tools/linux/build-qt.sh)
./tests/linux_test.sh    # the Linux version as it ships: launcher, Wine, Zink, X11 and Wayland shortcuts, anti-cheat
./tests/linux_window_test.sh   # the Linux settings window; --pictures <folder> saves pictures of the tabs and dialogs
./tests/vkcube_test.sh   # runs vkcube on lavapipe with the layer above Khronos validation, saves screenshots
./tests/dx12_test.sh     # runs a Direct3D 12 test game under Wine (vkd3d on lavapipe), loads phosphor_dx.dll into it
./tests/dx11_gl_test.sh  # the same for Direct3D 11, Direct3D 10 and OpenGL test games (Wine, lavapipe, llvmpipe)
./tests/dx9_32bit_test.sh  # Direct3D 9 (64- and 32-bit), 32-bit Direct3D 11 and OpenGL, and phosphor_load32.exe
./tests/update_test.sh   # update check and install against a local stand-in for GitHub (Wine)
```

The Wine tests need a prefix with 32-bit support: `WINEPREFIX=<dir> wineboot -i`, then run them with that
`WINEPREFIX`.

Packages (Ubuntu 24.04): `g++-multilib libx11-dev libxcb1-dev libwayland-dev mingw-w64 glslang-tools spirv-cross libvulkan-dev vulkan-tools mesa-vulkan-drivers vulkan-validationlayers xvfb imagemagick zip`, plus `wine64`, `wine32:i386` and `libgl1-mesa-dri` (also `:i386`, with `mesa-vulkan-drivers:i386`) for the Direct3D and OpenGL tests. For the Linux window: `g++-12 patchelf locales xdotool`.

## Tests

Every pull request and every push to `main` runs the whole suite on GitHub Actions (`.github/workflows/ci.yml`, Ubuntu
24.04 with Wine and Mesa's software drivers). A failing test fails the check, and a pull request is merged only when it
is green. Screenshots from the UI and filter tests are saved with each run (artifact `Phosphor-test-screenshots`).

| Test | What it checks |
| --- | --- |
| `tests/unit/run.sh` | Backend (Find also as a 32-bit Windows program): settings defaults, CRT models, `phosphor.ini` and per-game profiles, old keys, clamping, shortcuts, anti-cheat signs, where the filter draws the picture, the CRT model sample picture, preset files (reading untrusted bytes, canonical writing, safe file names) and NaN or hex values refused (Linux); update version compare, game list save and load, ignored programs (Wine); the mpv shader's passes compile with glslangValidator |
| `tests/firstrun_uninstall_test.sh` | UI at 300%: first-start questions and their answer on disk, version in the title, every tab, dark and Light theme, uninstall Cancel, keep and delete everything |
| `tests/linux_window_test.sh` | The Linux settings window on Qt's offscreen screen: every tab and settings page at all five text sizes, both themes and four window widths has no cut-off text; first start, a running game, anti-cheat note, sorting and removing games, models, profiles (add, save, undo, Autosave, changes kept while closed), presets, sliders by mouse and keyboard, shortcuts, theme, update button, Uninstall deletes only its own files, a system with a decimal comma. Then the download opens its window on X11 |
| `tests/model_preview_test.sh` | UI at 300%: the CRT model sample picture, pointing at a model changes nothing, the sample shown while pointing is the one you get, Undo, Custom brings its values back, light theme at 150% |
| `tests/presets_test.sh` | UI at 300%: the Presets list, Save as preset (canonical file, empty name refused), using a preset after a model, Import from a file and Paste with their confirmation and sample, NaN and out-of-range values cleaned, name clash Keep both, damaged files refused, Manage: copy as text, rename, delete; light theme at 150% |
| `tests/textsize_test.sh` | UI at 300%: text sizes, default window size, Reset size, scrolling, reopening |
| `tests/text_fit_test.sh` | UI at 300%, text sizes 70, 100 and 150%: no text is cut off on any tab, settings page, Ignored apps, Browse presets or the Filter Overlay. Uses its own build (`./build.sh textcheck`, never released), which checks each text it draws and the gaps, edges, columns, button widths and word counts of each layout (`tests/text_check.h`) |
| `tests/update_test.sh` | Update check and install against a local stand-in for GitHub. Like the suggestion test it runs `build/win/test/Phosphor.exe`, the only build that can use a local server |
| `tests/videos_test.sh` | Video players: the video look in a listed player only while switched on; UI at 300% for the Options switch, Videos tab, players switch, Add and Remove, Export for mpv, the Screen copy switch (off by default, runs the filter program only with an app listed, kept from an Experimental build's settings), a player open before Phosphor started, Edit video look and the Shape list |
| `tests/old_games_test.sh` | DirectX 8 and older (Experimental build): the screen copy starts for a listed DirectDraw stand-in with its own settings, stops with it, and stays off by default, for unlisted games and with anti-cheat; the Options switch |
| `tests/screen_hdr_test.sh`, `tests/windows/screen_hdr_test.ps1` | HDR through the screen copy (Experimental build) with Direct3D 9, 10 and OpenGL stand-in games: under Wine it starts, filters a test card and ends with the game, with nothing loaded into the game; on Windows the colors are measured against the same filter inside the game |
| `tests/screen_test.sh` | Screen copy under Wine (test card in place of the screen copy): the filter starts for a listed full-screen app, draws scanlines, keeps the picture in place over time, steps aside while the picture is black and comes back, and leaves windowed and unlisted apps alone |
| `tests/windows/games_test.ps1` | The whole app on a real Windows runner with Direct3D 9 to 12 stand-in games: Microsoft's compiler takes every shader variant, and each listed game gets the filter (32- and 64-bit, 9Ex, full screen, a very small window, a second game while the first is open) |
| `tests/windows/dither_test.ps1` | Dither blending, Find, Auto resolution and HDR in Vulkan on a real Windows runner in Direct3D 9 to 12, OpenGL and Vulkan, 64- and 32-bit, measured on the screen; `get_drivers.ps1` fetches the software driver OpenGL and Vulkan need there |
| `tests/windows/screen_test.ps1` | Screen copy on a real Windows runner with a stand-in app (job "Screen copy on Windows", full set or `windows_only`): the overlay shows over a full-screen app, has scanlines, lets clicks through, is left out of screenshots, and goes away when the app closes |
| `tests/system_dll_test.sh`, `tests/windows/system_dll_test.ps1` | Phosphor.exe and phosphor_screen.exe start with junk files named like Windows' DLLs next to them, under Wine and on real Windows; a program linked the usual way doesn't |
| `tests/windows/browser_test.ps1` | Screen copy with a real VP9 video (`video.html`) in full-screen Edge and Firefox on the Windows runner, mouse still: the filter keeps drawing, the video keeps playing and the page stays visible under the overlay, the picture holds still (the video's frame at the same place in every saved picture), scanlines, clicks through, steps aside on a black picture and comes back, no new frames on a still page, hides behind another window and when the browser closes |
| `tests/mpv_test.sh` | Export for mpv: the shader loads in a real mpv (Vulkan on Mesa's software renderer, gpu-next and gpu) and shows scanlines and the bezel |
| `tests/auto_shape_test.sh` | Auto shape finds the black bars in Direct3D 11, 9 and OpenGL, and keeps the whole frame without bars; Stretch to 4:3 (measured on the screen) |
| `tests/other_files_test.sh` | Files that aren't Phosphor's survive a start, the settings copy and both uninstall choices; a copy loose in a picked folder moves into its own folder |
| `tests/ignored_apps_test.sh` | Ignore: the check box beside the game's name, the Ignored apps window, its built-in groups and Add app |
| `tests/profiles_test.sh` | Three profiles per game, Save and Undo changes, unsaved changes after a restart, Autosave, sorting the list, Remove |
| `tests/games_list_test.sh` | The game list: Remove with two games that share a file name, listed games that have anti-cheat now, and a game still open from before an update |
| `tests/quit_test.sh` | Quitting turns the filter off in a running game; reopening brings it back; the app's switch turns it on again after Ctrl+F10; holding Ctrl+F6 shows the game without the filter |
| `tests/composite_test.sh` | Real composite: it changes a Direct3D 11 game's picture, and the Mega Drive timing differs; UI at 300%: the Signal page row, off by default, picking a console |
| `tests/dither_test.sh` | Dither blending in Direct3D 9 to 12 and OpenGL: checkerboard, columns and a narrow strip turn flat with the same light, still and scrolled, letters and a plain picture stay identical; UI at 300%: the switch and the SNES's exact size |
| `tests/auto_lines_test.sh` | Auto resolution (Experimental build): games that go from 217 to 240 lines, in every graphics API, 64- and 32-bit; Stable ignores it. At 300%: picking it, nothing found is saved, Ctrl+= goes on from it |
| `tests/interlace_test.sh` | 480i (Experimental build): brightness and line places of both fields, moving lines in a stand-in game, still ones at 480p and in Stable, the Resolution list |
| `tests/find_test.sh` | Find in Direct3D 9 to 12 and OpenGL: stand-in games that draw 217 lines. Ctrl+= in each: one line more, with the number in the picture |
| `tests/in_game_test.sh` | UI at 300% with a running game: Open settings and back, Find and using both sizes of its answer, more and fewer lines, clearing and changing shortcuts |
| `tests/pc_monitor_test.sh` | UI at 300%: PC monitor model, its switch to VGA and pixel art, Undo, the Resolution list's PC modes (lines and width), a TV model back to 240p and the earlier Game type, Custom with its limits |
| `tests/truer_crt_test.sh` | Vertical game turns the scanlines, Black level lifts the background, Limited darkens it; UI at 300% for the three new settings |
| `tests/bezel_test.sh` | Tube and bezel: picture fills the frame when off, bezel shrinks it and stays dark, side bars, curve, a smooth reflection |
| `tests/dx11_gl_test.sh`, `tests/dx12_test.sh`, `tests/dx9_32bit_test.sh`, `tests/vkcube_test.sh`, `tests/vulkan_test.sh` (32-bit, and HDR in Vulkan) | The filter in Direct3D 9 to 12, OpenGL and Vulkan stand-in games |

New features and settings get tests in the same pull request; a bug fix gets a test that fails without the fix.

## Files

| Path | What |
| --- | --- |
| `src/layer/phosphor_layer.cpp` | Vulkan layer: swapchain hooks, the CRT pass, hotkeys, GPU timing |
| `src/layer/runtime.*` | Game-side state shared by the layer and the Direct3D 12 module: settings, hotkeys, control and status blocks, log |
| `src/dx/phosphor_dx.cpp` | Direct3D/OpenGL module: start-up, DXGI Present hooks, the Direct3D 12 pass on the game's queue |
| `src/dx/d3d11.cpp`, `src/dx/d3d10.cpp` | Direct3D 11 and 10 passes, with the game's pipeline state saved and restored |
| `src/dx/opengl.cpp` | OpenGL pass: `wglSwapBuffers` hook, shared context, GPU fences |
| `src/dx/d3d9.cpp` | Direct3D 9 pass: Present/Reset/Release hooks, state block, shader variants |
| `src/shaders/grid_sm3.hlsl`, `src/shaders/signal_sm3.hlsl`, `src/shaders/crt_sm3.hlsl` | Shader model 3.0 ports of `signal.frag` (the first two) and `crt.frag` for Direct3D 9 |
| `src/dx/signal_taps.h` | Direct3D 9: each dot's share in the cable filter and real composite |
| `src/app/inject.*` | Loading the Direct3D/OpenGL module into a listed running game |
| `src/app/load32.cpp` | `phosphor_load32.exe`, the 32-bit helper that loads `phosphor_dx32.dll` into 32-bit games |
| `third_party/minhook` | MinHook (BSD-2), function hooks for the Direct3D 12 module |
| `tests/dx12game.cpp` | Direct3D 12 stand-in game for the Wine test |
| `tests/sm3check.cpp` | Checks that the Direct3D 9 shaders draw the same picture as `signal.frag` and `crt.frag` |
| `tests/dx11game.cpp`, `tests/glgame.cpp`, `tests/dx9game.cpp` | Direct3D 11/10, OpenGL and Direct3D 9 stand-in games (built 64- and 32-bit); they also check their own state survives each present |
| `src/layer/status.*` | Shared-memory status block for Flatline ([format](flatline-status.md)) |
| `src/shaders/signal.frag` | Signal pass: downsample to the original grid, cable filtering, tube gamma and color |
| `src/shaders/crt.frag` | CRT pass: energy-conserving scanlines, masks, glow, soft roll-off |
| `src/app/app.cpp` | The app window: running game card, game list, live settings (custom-drawn, dark, per-monitor DPI) |
| `src/app/games.*` | Game list, Vulkan loader settings file and registry entry, settings file writes |
| `src/app/install.*` | Portable or standard mode (first-start question), settings backup copy and restore, uninstall |
| `src/common/library.*` | Preset library: reading the index, safe file names, what a check adds or updates, the remembered state |
| `src/common/preset.*` | Presets: the `.phosphor` file format, reading untrusted files and clipboard text, canonical writing, safe file names |
| `src/app/update.*` | Manual update check and install from the `builds` branch, encrypted access token |
| `src/app/dialog.*` | Phosphor's own themed message and question dialogs (replace MessageBox and TaskDialog) |
| `tests/uidrive.cpp` | Presses buttons in Phosphor's dialogs for the Wine UI tests |
| `src/app/detect.*` | Finding the running game: windows, exe path as the loader sees it, Vulkan and anti-cheat checks |
| `src/app/anticheat.*` | Anti-cheat signs (same list as Flatline) |
| `src/common/control.h` | App-to-layer control block |
| `tests/fakegame.cpp` | Stand-in game for testing the app under Wine (window, vulkan-1.dll, layer messages) |
| `src/common/settings.*` | `phosphor.ini` reader |
