# Vyriz

Vyriz is a portable screenshot tool and annotation editor for Windows 10 and 11. Press **Print Screen**, draw with the left mouse button, then right-drag and release to capture a region. By default, Vyriz copies the result to the clipboard and saves a lossless PNG such as `2026-12/chrome_K4w7FmS2.png`. The folder groups captures by month and the filename starts with the active app.

[Download Vyriz 4.19.0](https://github.com/syzeXq/Vyriz/releases/tag/v4.19.0)

## User guides

- [English](docs/guide.en.md)
- [Українська](docs/guide.uk.md)
- [Русский](docs/guide.ru.md)

## Getting started

**Quick access.** Right-click a command in a tray submenu and select **Add to quick access**. Right-click a pinned item to remove it. When all six slots are occupied, choose which command to replace. The change is saved immediately. Recent files and temporary commands are excluded.

**Administrator rights.** In **Settings → Capture**, enable **Run as administrator on next launch**, save, exit via the tray and open Vyriz again. This applies to the whole app, including Windows startup. When Windows asks for approval, cancelling starts Vyriz normally. To return to normal privileges, uncheck the option and restart. For Print Screen alone use **Tools → Maintenance → Print Screen for admin windows…**.

1. Extract `Vyriz-4.19.0.zip` and run `Vyriz-x64.exe` on 64-bit Windows 10 or 11. Use `Vyriz-x86.exe` on 32-bit Windows 10.
2. Choose a language and theme. The first-run defaults are English and Dark. Use those settings or open the settings dialog to customize them.
3. Find Vyriz by the clock, including under the Windows tray overflow arrow. Right-click for capture, recording, OCR, recent captures and settings. More options are under **Capture modes** and **Tools**.

Vyriz was previously called Kadr. To upgrade, exit Kadr and run the Vyriz executable from the new ZIP. Vyriz keeps your existing settings, hotkeys and save location and opens older **.kadr** projects. The tray menu follows the app’s Dark, Light or System appearance.

Open a PNG, JPEG, BMP or TIFF from the tray to edit it on a scrollable canvas. Use **Ctrl + wheel** to zoom, **Ctrl + F** to fit the image and **Ctrl + 0** for actual size. **Exact region** previews a pixel-sized capture and can save three named regions. In **Settings → Capture → Record shortcut**, press the keys you want and select the capture action and profile.

Press **Ctrl + Alt + T** to recognize text from a region. The OCR window lets you edit the text, re-run recognition with an installed Windows language, or review likely email addresses, phone numbers, and IPv4 addresses before covering selected items.

Press **Ctrl + Alt + R** or choose **Record screen** in the tray. Record a region, one monitor, or the entire desktop. Press the shortcut again to stop. The initial MPEG-4 profile fits the recording within 854 × 480 pixels at 10 FPS.

Vyriz uses native Win32 and GDI. It runs without installation, administrator privileges or a dedicated graphics card. Capture, editing, file export and Windows OCR run locally. OCR uses the language packs installed in Windows.

In **4.3**, reopen the last capture from the tray, copy a recent capture's filename, path or file, and optionally sort screenshots into year/month folders. The editor now shows the capture profile and has a color eyedropper, HEX input, recent colors, a pixel grid and an original preview. Delayed captures show an on-screen countdown.

## Window capture and settings

After **Print Screen**, hover a window or native control and right-click once to capture its bounds. Right-drag selects a free region. Hold **Shift** while dragging to refine it with the keyboard before capture. Capture works with the settings window open. Two alternating outline colors, fill color and opacity are available under **Settings → Highlight**. Use **Settings → Fonts** to choose independent settings, tray, toolbar and annotation fonts. **Settings → Appearance → Color palette** offers 20 presets, including **Black and white**, **Minimal** and adaptations of familiar editor and terminal palettes. [VS Code themes](https://marketplace.visualstudio.com/items?itemName=zhuangtongfa.Material-theme) · [Windows Terminal palettes](https://learn.microsoft.com/windows/terminal/customize-settings/color-schemes) · [Catppuccin palette](https://catppuccin.com/palette/)

## Multiple displays

Set **Settings → Displays** to use all displays, the display under the pointer, the primary display, or the display with the active window for interactive capture. Limiting capture to one display reduces memory usage. **Entire desktop** and **Exact region** continue to cover all displays.

## History and quick access

In the tray, open **Recent captures → Capture history** to search, preview and favorite saved images. Copy an image or reuse its upload link in one click. Select multiple captures to rearrange and combine them into a strip or grid. **Tools** can open the clipboard as a canvas or open a drop window. An image dropped on an open canvas becomes a movable layer. In **Settings → Appearance → Tray commands**, pin up to six actions, including Google Lens. **Pinned commands first** puts everything else in **All commands**. **Ctrl + Alt + G** starts Lens region search. Change it in **Settings → Hotkeys**.

## Share screenshots by link

**Ctrl + Alt + U** captures and shares one region. Choose **Tools → Sharing → Preview and share** to review or redact it before uploading. Enable this mode for the hotkey under **Settings → Upload**. For automatic uploads, use **Settings → Upload** and select **BasePic** or **Kappa**. BasePic is the default. Both hosts are free and require no account or API key. Vyriz checks that each link serves a browser-viewable PNG or JPEG before copying it. Uploads run in the background and are off by default. Anyone with the resulting link can open the image. Use **Tray → Tools → Sharing → Recent uploads** to open, copy or delete the last 20 uploads across restarts. If an upload fails, choose **Tools → Sharing → Retry last upload** to retry with either host.

Choose **Tray → Tools → Text and search → Search region with Google Lens** to select and search an image. Vyriz uploads the selected region to the selected image host, then opens Google Lens in your browser. You can also search an existing image from **Recent uploads**.

## Updates

Choose **Tools → Maintenance → Check for updates** in the tray. The update dialog shows the release notes and the download progress. Use **Settings → Updates** to control startup checks, automatic installation and post-update notes. **Save** applies settings and leaves the window open. **Autosave settings** saves changes when switching sections, closing settings or restarting for an update. With autosave off, unsaved edits trigger a choice to save, discard or wait. Vyriz downloads only changed app files and keeps a rollback copy until the new version starts.

If you are running 4.4 or earlier, extract the 4.5 ZIP once to get the built-in updater.

## Build from source

Use a MinGW-w64 toolchain with a C++17 compiler and Windres. Run these commands from Linux or MSYS2.

```sh
sh build.sh x64
sh build.sh x86
```

For the recording executable and its corresponding source, see [FFmpeg build and license](third_party/ffmpeg/README.md).

The outputs are `build/Vyriz-x64.exe` and `build/Vyriz-x86.exe`. The application uses Windows Imaging Component for image codecs. Only the OCR command starts the Windows PowerShell WinRT projection.

[All releases](https://github.com/syzeXq/Vyriz/releases)

Vyriz 4.12 adds per-application capture profiles, adjustable pins, side-by-side comparison with a draggable divider, annotation templates, batch export, Markdown bug reports, an upload queue, and recording markers and trimming. See the user guides for each workflow.

Vyriz 4.13 adds on-demand OCR search in capture history and cleanup through the Windows Recycle Bin. History shows the paths and size before moving files and protects favorites.

Vyriz 4.14 adds a ten-second recording test, uploads saved for later, regions that follow an active window, app and date filters in capture history, and contextual help beside settings.

Vyriz 4.14.1 adds direct upload queue actions, clearer shortcut conflicts, copyable recording test results, and coverage checks for saved regions across displays.

Vyriz 4.15 adds lightweight live region capture, direct OCR clipboard output, recording history, and a recoverable queue for failed screenshot saves.

Vyriz 4.15.1 restores failed screenshot saves after restart and checks free space before recording.

Vyriz 4.16 adds segmented screen recording, grouped recording history, and low-space protection during recording.

Vyriz 4.17 adds video frame export, stream-copy joining, marker navigation, a live recording shortcut in the tray, profile comparison and editable OCR tables.

Vyriz 4.18 adds recording pause, a microphone test, editable draft recovery, layer picking and ordering, region coordinates, framed copying, private review before sharing and OCR table structure controls.
