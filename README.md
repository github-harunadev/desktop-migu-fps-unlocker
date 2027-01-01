# Desktop Migu FPS Unlocker & Limiter

[![works on my machine badge](https://cdn.jsdelivr.net/gh/nikku/works-on-my-machine@v0.4.0/badge.svg)](https://github.com/nikku/works-on-my-machine)

Overrides [Desktop Migu](https://github.com/mercen-lee/desktop-migu)'s rendering and window-tracking frame rate to any
desired target FPS (higher or lower than default).

https://github.com/user-attachments/assets/27121003-5cee-4a05-8378-7468c0e78e90

> This mod is made by Gemini 4 Neon.

## Why Windhawk mod, instead of contributing to Desktop Migu directly?
> In this section 'I' mean harunadev, not Gemini. I specifically asked Gemini to make a windhawk mod for it.
- Desktop Migu is a separate program with frequent updates. I acknowledge that building Desktop Migu by myself would always be a ton of times better than hot-wiring, but I suspected that each Migu's update would undo the patch I've done, and I have no intent to frequently update, since this is super-duper-not-required-side-project for me.
- About contributing to Desktop Migu, similar to the reason above, I recognize that the original developer of Desktop Migu would already be capable of making this feature, and everyone would still be perfectly fine with 20 FPS.

## Disclaimer

- **Power & Resource Consumption:** Enabling a custom FPS higher than Desktop
  Migu's default (along with smooth animation interpolation and high-FPS window
  tracking) will increase CPU, GPU, and power consumption—especially on laptops
  or battery-powered devices. Choose a reasonable Target FPS or lower it when
  on battery.
- **Compatibility with Future Updates:** This mod relies on runtime hooks and
  binary pattern matching for Desktop Migu's internals. Newer updates to
  Desktop Migu may break this mod or cause unexpected behavior until the mod is
  updated; if issues occur after an update, disable this mod in Windhawk.
- **Native Feature Overlap:** Some features provided by this mod (such as
  higher frame rates, smoother animation, or faster window tracking) may be
  implemented natively in Desktop Migu in the future. Keep an eye on Desktop
  Migu's updates and release notes, and disable or uninstall this mod if it
  becomes unnecessary.

## How to Install
1. Open Windhawk
2. Go to Settings, enable Developer mode
3. Back to the mod list, scroll way down and press Create new mod
4. On the code editor, copy the content of [desktop-migu-fps-unlocker.wh.cpp](https://github.com/github-harunadev/desktop-migu-fps-unlocker/blob/main/desktop-migu-fps-unlocker.wh.cpp) to the code editor
5. Compile and enjoy!

## What this mod does

- **Custom Target FPS:** Overrides the internal wake intervals and paces
  window redraws to your exact desired FPS (e.g. 30, 60, 120, 144, 165, 240, or
  even lower values like 10–15 FPS to save power).
- **Smooth Animation Interpolation (optional, enabled by default):** When Target
  FPS is above 20, interpolates Migu's 3D skinned mesh, blink, fringe, and mouth
  between 20 Hz keyframes and displays her live 120 Hz physics mesh during
  direct interactions (dragging, falling, pulling twin-tails, pressing,
  brushing) — keeping animation speed, physics, audio, and lip-sync 100%
  identical to stock.
- **High-FPS Window Tracking (optional, enabled by default):** Raises
  `Desktop::scan()`'s 50 ms (20 FPS) window-tracking interval on Windows to
  match your Target FPS so Migu stays smoothly locked to moving windows she
  sits or walks on.
- **VSync Unlock (optional, enabled by default):** Overrides DXGI SwapChain
  `Present`/`Present1` sync interval to `0` so your Target FPS isn't capped by
  your monitor's refresh rate. DirectComposition remains composited by DWM
  without screen tearing.
- **Fullscreen & Idle Power Saving:** Automatically stops injecting extra
  redraws whenever Desktop Migu hides for fullscreen apps or occlusion, and
  keeps the 300 ms fullscreen poll interval untouched.

Settings update live without needing to restart Desktop Migu.

## How Desktop Migu's timing works

Out of the box, Desktop Migu uses four separate frame-rate limits:
1. **Cel animation rate (20 FPS / 50 ms):** Character animation poses, voice
   lip-sync, and comic doodles advance at a fixed 20 Hz simulation clock.
2. **Event-loop wake intervals (60 Hz idle / 120 Hz dragging):** The desktop
   overlay wakes at 60 Hz normally and 120 Hz while chasing a cursor/window.
3. **Window-tracking scan rate (20 FPS / 50 ms on Windows):** `Desktop::scan()`
   only polls window positions every 50 ms while Migu sits/walks/jumps around
   windows (and every 200 ms on the desktop floor), making her lag behind a
   window you drag.
4. **DXGI VSync (`PresentMode::Fifo`):** `IDXGISwapChain::Present(1, 0)` caps
   presentation to the display's refresh rate.
