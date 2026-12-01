# FFmpeg screen recorder

Vyriz launches FFmpeg 7.1.3 as the separate recorder executable when recording starts. The recorder uses the stock FFmpeg source with a Windows DPI awareness manifest linked into the executable. This build uses the LGPL 2.1 or later configuration. See [the bundled license](COPYING.LGPLv2.1) and [FFmpeg licensing notes](LICENSE.md).

The corresponding source is available beside the Windows ZIP in the [4.5.0 GitHub release](https://github.com/syzeXq/Vyriz/releases/tag/v4.5.0). The source tarball SHA-256 is:

    f0bf043299db9e3caacb435a712fc541fbb07df613c4b893e8b77e67baf3adbe

Use a MinGW-w64 toolchain, NASM and Make. Extract the tarball, create an empty build directory, and invoke `sh /path/to/Vyriz/tools/build-recorder.sh x64 /absolute/path/to/ffmpeg-7.1.3`. Use `x86` for a 32-bit build. Rename the resulting `ffmpeg.exe` to `recorder-x64.exe` or `recorder-x86.exe` and keep it beside the matching Vyriz executable.
