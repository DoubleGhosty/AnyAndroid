# WebView2 (Microsoft)

`WebView2.h` comes from the NuGet package `Microsoft.Web.WebView2` 1.0.4370.26
(`build/native/include/WebView2.h`), unchanged, under the BSD-style licence of `LICENSE`. The
package's SHA-512, as nuget.org publishes it:
`6y+vmgBDP/1YeSZiQt9JRSj3w5ffdiL/uu/SwIQ3hSgyvqcnRGunhOvwGGG5WOrDp150G6MP8JjRG8AtW5FZ5w==`.

`aa_webview2_uuids.h` is generated from it by `tools/gen-webview2-uuids.py` (MinGW's `__uuidof`).

The loader `WebView2Loader.dll` is a binary and stays outside the repository:
`tools/fetch-android-inputs.sh <dir> --webview2` downloads the same package and checks it. At run
time AnyAndroid takes it from `AA_WEBVIEW2_LOADER`, or beside `anyandroid.exe` (ADR-010).
