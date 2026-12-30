# Third-party software

Bloodym's own code is under the [MIT license](LICENSE). The app also contains the following work by others.

| Part | License | Text |
| --- | --- | --- |
| [Blood](https://github.com/anomalyco/blood) runtime and packages | MIT, with its own notices | `assets/licenses` |
| [FFmpeg](https://ffmpeg.org) 9.1, in the Mac and Linux downloads | LGPL 2.1 or later | `FFmpeg-LGPL.txt` in the app, or in `/usr/share/doc/bloodym` |
| [wgpu-native](https://github.com/gfx-rs/wgpu-native), in the Linux download only | MIT or Apache 2.0 | `linux/wgpu-native-LICENSE.txt` |
| [QuickJS-NG](https://github.com/quickjs-ng/quickjs) 0.19.0, in the Windows unlock helper | MIT | [quickjs-ng/quickjs](https://github.com/quickjs-ng/quickjs/blob/master/LICENSE) |
| [yt-dlp/ejs](https://github.com/yt-dlp/ejs), with meriyah and astring | Unlicense, ISC and MIT | `assets/solver` |
| [Geist](https://github.com/vercel/geist-font) font | SIL Open Font License 1.1 | `assets/fonts/Geist-OFL.txt` |
| [Grenze Gotisch](https://github.com/Omnibus-Type/Grenze-Gotisch) font | SIL Open Font License 1.1 | `assets/fonts/GrenzeGotisch-OFL.txt` |

## FFmpeg

The Mac app uses unmodified FFmpeg as four separate libraries in `Bloodym.app/Contents/Frameworks`. The Linux package keeps the same four in `/usr/lib/bloodym/lib`. The source code is attached to every release next to the downloads, and `scripts/ffmpeg` is the exact script that builds it. You may replace these libraries with your own build; on a Mac, sign the app again afterwards with `codesign --force --deep --sign - Bloodym.app`.
