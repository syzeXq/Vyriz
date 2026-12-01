# Kadr

Kadr is a portable screenshot tool and annotation editor for Windows 10. Press **Print Screen**, draw with the left mouse button, then right-drag and release to capture a region. By default, Kadr copies the result to the clipboard and saves a lossless PNG.

[Download Kadr 4.3.0](https://github.com/syzeXq/kadr/releases/tag/v4.3.0)

## User guides

- [English](docs/guide.en.md)
- [Українська](docs/guide.uk.md)
- [Русский](docs/guide.ru.md)

## Getting started

1. Extract `Kadr-4.3.0.zip` and run `Kadr-x64.exe` on 64-bit Windows 10 or `Kadr-x86.exe` on 32-bit Windows 10.
2. Choose a language and theme. The first-run defaults are English and Dark. Use those settings or open the settings dialog to customize them.
3. Find Kadr by the clock, including under the Windows tray overflow arrow. Right-click it to choose a capture mode or open settings.

Open a PNG, JPEG, BMP or TIFF from the tray to edit it on a scrollable canvas. Use **Ctrl + wheel** to zoom, **Ctrl + F** to fit the image and **Ctrl + 0** for actual size. **Exact region** previews a pixel-sized capture and can save three named regions. In **Settings → Capture → Record shortcut**, press the keys you want and select the capture action and profile.

Press **Ctrl + Alt + T** to recognize text from a region. The OCR window lets you edit the text, re-run recognition with an installed Windows language, or review likely email addresses, phone numbers, and IPv4 addresses before covering selected items.

Press **Ctrl + Alt + R** or choose **Record screen** in the tray. Record a region, one monitor, or the entire desktop. Press the shortcut again to stop. The initial MPEG-4 profile fits the recording within 854 × 480 pixels at 10 FPS.

Kadr uses native Win32 and GDI. It runs without installation, administrator privileges or a dedicated graphics card. Capture, editing, file export and Windows OCR run locally. OCR uses the language packs installed in Windows.

In **4.3**, reopen the last capture from the tray, copy a recent capture's filename, path or file, and optionally sort screenshots into year/month folders. The editor now shows the capture profile and has a color eyedropper, HEX input, recent colors, a pixel grid and an original preview. Delayed captures show an on-screen countdown.

## Build from source

Use a MinGW-w64 toolchain with a C++17 compiler and Windres. Run these commands from Linux or MSYS2.

```sh
sh build.sh x64
sh build.sh x86
```

For the recording executable and its corresponding source, see [FFmpeg build and license](third_party/ffmpeg/README.md).

The outputs are `build/Kadr-x64.exe` and `build/Kadr-x86.exe`. The application uses Windows Imaging Component for image codecs. Only the OCR command starts the Windows PowerShell WinRT projection.

[All releases](https://github.com/syzeXq/kadr/releases)
