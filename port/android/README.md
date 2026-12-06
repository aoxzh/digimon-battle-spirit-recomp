# Android host

Gradle + NDK project for Digimon Battle Spirit Recomp.

Package id: `jp.digimonbs.nativeport`

## Local setup

1. Create `local.properties` with your SDK path (gitignored):

```
sdk.dir=/path/to/Android/Sdk
```

2. Build a debug APK with Android Studio or `./gradlew :app:assembleDebug`.
3. Install, then copy **your own** files (never from this repo):

```
adb push /path/to/game.wsc /sdcard/Android/data/jp.digimonbs.nativeport/files/game.wsc
adb push /path/to/bios.rom /sdcard/Android/data/jp.digimonbs.nativeport/files/bios.rom
```

Do not share an APK that embeds lifted game code from your dump.

Repository: https://github.com/aoxzh/digimon-battle-spirit-recomp · X: https://x.com/aoxzh
