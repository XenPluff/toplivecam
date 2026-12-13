# TopLiveCam Windows companion

Adds a **TopLiveCam** camera on Windows 11 24H2+ using Windows' built-in virtual camera support. No OBS or other camera software.

## Build (on a Windows PC or via GitHub Actions)
- Run the "Windows companion" workflow (Actions tab), or locally with Visual Studio 2022 + Windows 11 SDK:
  `cmake -S native/windows-camera -B build -A x64 && cmake --build build --config Release`
- Copy `TopLiveCam.Camera.dll` and `TopLiveCam.Camera.Host.exe` into `electron/native/`, then package `electron/` with `@electron/packager`.

## Use
1. Open TopLiveCam, unlock, start a live session.
2. Press **Turn on** under "Windows camera".
3. In Zoom/Telegram/Teams, pick **TopLiveCam** as the camera.

The camera exists only while the companion runs, for the current Windows user, and carries only the transformed video.

## Troubleshooting
- Camera not listed: restart the other app after turning the camera on; check Settings → Privacy → Camera allows desktop apps.
- Black picture: the live session isn't showing transformed video yet.
