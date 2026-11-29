# Experimental Aperture for Waydroid

The normal desktop shortcut opens the stock LineageOS Camera. Use this separate app only for recording experiments.

This recipe builds the upstream Aperture debug application ID `org.lineageos.aperture.dev` for installation alongside the stock camera. It uses LineageOS 20 Aperture commit `8fa490c1cfaf7a5892b903d5238e77f9bebde579` and the project's CameraX 1.4.0-alpha04 artifacts from revision `c8fdd97d7a0a080cb520acd7855717b9f60cec1f`. The recipe verifies the CameraX Java source archive, POM and original AAR against SHA-256 hashes before applying the source change.

The stream-pair change applies to the Waydroid ARM64 rear camera reporting EXTERNAL and exposing the hardware-accelerated Venus AVC encoder. It enables one PRIVATE preview plus one PRIVATE recording surface. Video mode selects a 16:9 preview to preserve the recording's full image and passes the UI frame rate to CameraController. Other cameras use their upstream stream negotiation and preview defaults.

## Build

Install JDK 17 and the Android SDK with platform 33 and build-tools 34.0.0. The upstream wrapper fetches Gradle 8.5, Android Gradle Plugin 8.2.1 and Kotlin 1.7.10. Run from this recipe directory.

```sh
ANDROID_HOME=/path/to/android-sdk JAVA_HOME=/path/to/jdk17 ./build.sh ./Aperture-canary.apk
```

The Android tools keep the separate debug signing identity in `$ANDROID_USER_HOME`. The recipe defaults this to `$XDG_STATE_HOME/waydroid-camera/aperture-canary` or `~/.local/state/waydroid-camera/aperture-canary`. Reuse that directory for upgrades to an installed canary. The APK and keystore remain local.

## Install and record

With Waydroid running, install the APK. Open **Aperture (Waydroid)** in the app launcher, or start it by its application ID.

```sh
waydroid app install ./Aperture-canary.apk
waydroid app launch org.lineageos.aperture.dev
```

Choose the rear lens and **Video**, then open **Pro**. Set the resolution to **1080p** or **2160p** and choose **30 FPS** or **60 FPS**. Use the system's Performance profile for 2160p at 60 fps. Close the panel and tap the shutter to start and stop the recording.

## Check the live preview

Launch the app from the desktop shortcut, switch from Photo to Video and back to Photo, then return to the home screen and reopen the shortcut. Move the camera during each step. The preview should follow the movement in both modes and after reopening. CameraX 1.4.0-alpha04 replaces the preview use case when its resolution selector changes. The app reconnects the view to that new use case so frames keep reaching the display.

## Check a saved portrait clip

Copy your clip to a computer with FFmpeg and Python 3.10 or later. Pass its selected resolution and frame rate to the checker.

```sh
python3 check-recording.py clip.mp4 2160p 60
```

The checker decodes the entire video, reads its MP4 rotation, and checks the coded frame dimensions and sample timestamps. Repeat at each resolution and frame rate. In handset tests, the patched app saved full-resolution portrait video at 60.00 fps at 1080p and 59.68 fps at 2160p. Both files decoded in full. A 2160p60 portrait recording from the original app on the tested image averaged 13.47 fps. Its 1080p60 setting produced cropped 1080×1440 video.
