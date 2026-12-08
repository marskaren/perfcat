# Optional battery API helper

Package `com.perfcat.battery`, minSdk 29 / targetSdk 36, contract `perfcat-battery-api-v1`.
This helper exposes public BatteryManager properties to PerfCat's existing shell helper.
It does not instrument the game or collect its frames, require Root, or grant access to
another app's private data. PerfCat's native battery path works without it.

Build with `pwsh -NoLogo -NoProfile -File android-api/Build-AndroidApi.ps1`.
The script expects Android SDK platform 36, build-tools 36.1.0 and JDK 25; SDK/JDK
paths are parameters. Output: `android-helper/build/android-arm64/perfcat-battery.apk`.
Keep the signing key under ignored `work/wifi-power/android-api/keys` for upgrades.
Never add that directory to the repository or package. A different signer is a
visible install failure; PerfCat never automatically uninstalls the existing APK.

The exported provider requires DUMP permission and explicitly checks shell UID 2000.
The shell opens a randomly assigned loopback TCP listener using a new 128-bit token.
Every request proves that token; there is no external Wi-Fi listener or PC forwarding.
The INTERNET permission permits this loopback transport. Raw public counters are
decimal strings so unsupported sentinels and 64-bit values remain intact.

A short-lived foreground service with a notification keeps the provider available.
There is no periodic battery polling in the APK: the native helper requests readings.
Ten seconds without authenticated requests closes the listener and stops the service.
Force-stop or startup restrictions cause the PC/native path to continue with its
available sources; a new probe/session can reopen the optional channel.

See [implementation](../docs/acceptance/wifi_temperature_power/IMPLEMENTATION.md)
and [acceptance](../docs/acceptance/wifi_temperature_power/REPORT.md) for supported
device evidence, unit conventions, freshness and power/energy limitations.
