# Glowfly

A one-button night-forest flyer for the **Sony α6500 (ILCE-6500)**, written as an Android app for the camera.

You guide a firefly through gaps between tree trunks. Each trunk you pass scores a point, and the game speeds up with every point. All art and sound are generated in code; the game ships no image or audio files apart from the launcher icon.

> Not affiliated with Sony.

| Title | Flying | Pause menu |
|---|---|---|
| ![Title screen](docs/title.png) | ![Gameplay](docs/play.png) | ![Pause menu with volume settings](docs/menu.png) |

These screenshots come from the PC test build, which renders the same frames as the camera.

## How it plays

- Press a button or tap the screen to flap. Gravity pulls the firefly down between flaps.
- Pass between the trunks to score. Each point makes the firefly 0.02 px per frame faster (capped), and the gaps slowly get narrower.
- Hitting a trunk or the forest floor ends the run. The best score is kept between launches.
- MENU pauses the game. The pause menu sets the volume of the sound effects and of the cricket ambience (0–10 each, kept between launches) and has Resume and Quit. After Resume in the middle of a run, the game waits for your next flap.

## Controls

| Action | Button |
|---|---|
| Flap / start | Shutter (full press), control wheel centre, C1, wheel up, or tap the screen |
| Pause menu | MENU, or tap the speaker icon (top left) on the title and game-over screens |
| Quit | MENU, then Quit |

In the pause menu:

| Action | Button |
|---|---|
| Choose a row | Wheel up / down, or turn the control wheel |
| Change a volume | Wheel left / right, the rear dial, or tap **−** / **+** or the bar itself |
| Select (Resume / Quit) | Wheel centre, shutter or C1, or tap the row |
| Close the menu | MENU |

A half press of the shutter does nothing.

## Technical notes

- **Rendering:** C renders 320×240 in 0x00RRGGBB, then scales it 2× into the 640×480 RGB565 surface through `ANativeWindow`. Drawing the same frame through an Android `Canvas` with scaling cost ~29 ms a frame on the camera; writing the surface directly keeps the game at the display's ~30 fps (29 measured). A Canvas path remains as a fallback.
- **Speed:** the Cortex-A5 has no NEON and no hardware divide. The inner loops avoid `/` and `%`, and the library is built with `-mfpu=vfpv3-d16`. On the camera a frame takes about 7–9 ms to draw plus about 9 ms to copy to the screen, out of 33 ms.
- **Sound:** a software mixer (flap, score, hit, fall, best-score jingle, looping crickets) at 48 kHz stereo, played through the firmware's `com.sony.scalar.media.AudioTrack`. The camera's regular Android audio output is a null sink. The audio code comes from [a6500-doom](https://github.com/gottenvuran/a6500-doom); see its `docs/NOTES.md` for how the firmware audio works.
- **Game logic:** one fixed step per displayed frame. A second step catches up after a stall longer than ~55 ms.
- **Input latency:** each frame first takes the window buffer, which blocks until the display can take a frame, and only then reads input, steps and draws. A press made while waiting for the display therefore shows up in the next frame. The window buffer is uncached, so the 2× copy only writes to it and never reads it back: reading back cost ~18 ms a frame.

## Building

The build doesn't use Gradle. It needs these tools in `tools/` (the paths are ignored by git; symlinks are fine):

- `tools/android-sdk` with build-tools 34.0.0, platform android-16 and NDK 23.2.8568313
- `tools/jdk`: JDK 17

If there is no `debug.keystore` in the repo root, the build creates one.

```sh
app/build.sh          # -> app/glowfly.apk
```

### PC test build

`host/host.c` runs the game on Linux with an autopilot, including a scripted visit to the pause menu (keys and a tap). It writes screenshots as PPM files, a WAV of the sound and the saved settings to `host/out`:

```sh
gcc -O2 -std=gnu99 -o host/glowfly-host host/host.c app/jni/game.c app/jni/gfx.c app/jni/sound.c -lm -lpthread
./host/glowfly-host host/out 900 6
```

## Installing

You need adb over Wi-Fi, enabled with [OpenMemories: Tweak](https://github.com/ma1co/OpenMemories-Tweak):

```sh
adb connect <camera-ip>:5555
adb install -r app/glowfly.apk
adb shell am start -n dev.glowfly/.GlowflyActivity
```

**Quit with MENU → Quit before reinstalling or stopping the app.** If the process is killed while its firmware audio session is open, for example with `am force-stop` or `adb install -r` during play, the camera has no sound until it is restarted.
