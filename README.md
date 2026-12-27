# ESP32-CAM Text and Handwriting Reader

An ESP32-CAM sends pictures over your Wi-Fi router to an Android app. The app reads printed and handwritten text from them.

## How it works

```
ESP32-CAM  --->  Wi-Fi router  --->  Android app  --->  text
                                          |
                                          +--> Gemini API (internet, if a key is set)
```

The app chooses the reader in this order:

1. **Gemini API**, in every mode, when a key is saved and it can be reached. This needs internet.
2. **TrOCR**, offline, for handwritten mode when it is selected in Settings. English only, and slower.
3. **Google ML Kit**, offline and fast.
4. **Tesseract.js**, as the last fallback.

With Gemini, the picture is sent to Google. Leave the key empty to keep pictures on the phone.

## Folders

| Path | Contents |
| --- | --- |
| `esp32-camera/` | Camera firmware (PlatformIO, FreeRTOS) |
| `esp32-text-app/` | Android app (Capacitor 8, Vite) |
| `.github/workflows/build-android.yml` | Builds the APK on GitHub |

## What you need

- AI-Thinker ESP32-CAM and ESP32-CAM-MB programmer
- USB data cable
- A 2.4 GHz Wi-Fi router
- VS Code with the PlatformIO extension
- An Android phone
- A Gemini API key (optional)

## 1. Flash the camera

1. Make a copy of `esp32-camera` outside the repository.
2. In the copy, open `src/main.cpp` and set `WIFI_SSID` and `WIFI_PASS`.
3. Open the copy in VS Code and click **Upload** in PlatformIO.
4. Open the Serial Monitor (115200 baud) and press reset.
5. Note the address it prints, for example `http://192.168.1.25`.

Never upload your real Wi-Fi password to GitHub.

## 2. Build and install the app

1. On GitHub, open **Actions**, then **Build Android APK**.
2. Click **Run workflow** and wait for the green tick.
3. Under **Artifacts**, download `ESP32-Text-Reader-apk`.
4. Extract it and install `app-debug.apk` on your phone.

## 3. Use it

1. Connect the phone to the same router as the camera.
2. In the app, open **Settings**.
3. Enter the camera address as **ESP32 IP Address**, without `http://`.
4. Optional: paste your Gemini API key.
5. Press **Save & Reconnect**.
6. Point the camera at the text and press capture.

## Camera addresses

| Address | Result |
| --- | --- |
| `/` | Web page with live view |
| `:81/stream` | Live video, 640x480 |
| `/cam-lo.jpg`, `/cam-mid.jpg` | One live frame, 640x480 |
| `/capture.jpg`, `/cam-hi.jpg` | One photo, 1600x1200 |

## FreeRTOS design

- `cameraTask` is the gatekeeper: only this task uses the camera.
- A mutex protects the newest frame.
- Two binary semaphores request a photo and signal that it is ready.
- The video stream runs on its own server, so it does not block photos.
- A slow viewer skips old frames, so delay does not build up.

## Problems

| Problem | Check |
| --- | --- |
| App cannot find the camera | Same router, correct IP address |
| Camera does not join Wi-Fi | Name, password, 2.4 GHz network |
| `CAMERA or PSRAM FAIL` | Camera cable and power supply |
| Gemini is not used | API key and internet connection |

## Limits

- Gemini and TrOCR were added to the Android app only, not iOS.
- `build-apk.ps1` does not download the TrOCR model. Use GitHub Actions for a build with TrOCR.

## License

MIT. See [LICENSE](LICENSE). Based on an original project by Ibrahim.
