# Glowfly

A one-button night-forest flyer for the **Sony α6500 (ILCE-6500)**, written as an Android app for the camera.

You guide a firefly through gaps between tree trunks. Each trunk you pass scores a point, and the game speeds up with every point. All art and sound are generated in code; the game ships no image or audio files apart from the launcher icon.

> Not affiliated with Sony.

## How it plays

- Press a button or tap the screen to flap. Gravity pulls the firefly down between flaps.
- Pass between the trunks to score. Each point makes the firefly 0.02 px per frame faster (capped), and the gaps slowly get narrower.
- Hitting a trunk or the forest floor ends the run. The best score is kept between launches.

## Controls

| Action | Button |
|---|---|
| Flap / start | Shutter (full press), control wheel centre, C1, wheel up, or tap the screen |
| Quit | MENU |

A half press of the shutter does nothing.

## Technical notes

- **Rendering:** C renders 320×240 in 0x00RRGGBB, then scales it 2× into the 640×480 RGB565 surface through `ANativeWindow`. Drawing the same frame through an Android `Canvas` with scaling cost ~29 ms a frame on the camera; writing the surface directly keeps the game at the display's ~30 fps. A Canvas path remains as a fallback.
- **Speed:** the Cortex-A5 has no NEON and no hardware divide. The inner loops avoid `/` and `%`, and the library is built with `-mfpu=vfpv3-d16`. A frame takes about 7 ms of CPU time on the camera.
- **Sound:** a software mixer (flap, score, hit, fall, best-score jingle, looping crickets) at 48 kHz stereo, played through the firmware's `com.sony.scalar.media.AudioTrack`. The camera's regular Android audio output is a null sink. The audio code comes from [a6500-doom](https://github.com/gottenvuran/a6500-doom); see its `docs/NOTES.md` for how the firmware audio works.
- **Game logic:** one fixed step per displayed frame. A second step catches up after a stall longer than ~55 ms.

## Building

The build doesn't use Gradle. It needs these tools in `tools/` (the paths are ignored by git; symlinks are fine):

- `tools/android-sdk` with build-tools 34.0.0, platform android-16 and NDK 23.2.8568313
- `tools/jdk`: JDK 17

If there is no `debug.keystore` in the repo root, the build creates one.

```sh
app/build.sh          # -> app/glowfly.apk
```

### PC test build

`host/host.c` runs the game on Linux with an autopilot. It writes screenshots as PPM files, plus a WAV of the sound, to `host/out`:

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

**Quit with MENU before reinstalling or stopping the app.** If the process is killed while its firmware audio session is open, for example with `am force-stop` or `adb install -r` during play, the camera has no sound until it is restarted.
