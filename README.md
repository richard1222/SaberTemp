# SaberTemp

SaberTemp v1.02 - by Richard (Saber)

WHAT IT IS
SaberTemp is a stability tester for overclocked PS3s. Overclocking with Evilnat is easy - knowing whether your overclock is actually stable and safe is the hard part. SaberTemp answers that: it stresses your console while watching its temperatures, and tells you whether your clocks held up.

WHAT IT DOES
- Timed stress test (5 / 10 / 15 / 30 minutes): loads the CPU and GPU hard while sampling CPU and RSX temperatures and fan speed every second.
- Live test screen: current and peak temperatures, elapsed time, and the overclock values being tested, read from your own overclock.txt.
- Safety ceilings: warns as temperatures approach the limit and automatically stops the test if either sensor gets too hot - the test protects the console instead of cooking it.
- Verdict + log: every run ends with a result (completed / stopped by you / aborted for temperature) and is written to a log, so you can compare runs - before and after a repaste, or at different clock speeds.
- Game temps: the bundled logger plugin (sabertemp.sprx) samples CPU/RSX temperatures every 10 seconds while you play; the Game Temps screen installs it (plugin file + boot_plugins.txt entry, with backup and verified write), reports the last session's peaks/averages/duration, and can remove it again.
- Live dashboard the rest of the time: CPU/RSX temperatures, fan speed, hard drive space, firmware/CFW, uptime, IP address, and resolution at a glance.

WHY IT'S BETTER
- Booting to the XMB proves nothing - an overclock can idle fine and still crash or overheat under real load. SaberTemp puts the load on and watches what matters.
- Peaks, not guesses: you see the hottest your CPU and RSX actually got during the run, not one snapshot.
- Built for overclockers: it reads your overclock.txt and shows exactly which clocks each run tested.

Requirements: PS3 with CFW or HEN. Made for overclocked consoles (for example an Evilnat overclock); useful on stock clocks too.

## Build

PSL1GHT + SDL2 (family stack, same as Controller Tester).

```
make pkg        # builds saber_temp.pkg (builds + bundles the logger plugin too)
make host-test  # host-side unit tests for the pure logic
make sprx       # rebuild only the logger plugin
```

The companion game-session logger plugin lives in `sprx/`. This
SDK install has no PRX build rules, so `sprx/build_sprx.sh` uses a
hand-rolled route: the plugin is linked as a base-0 shared ELF with
`sprx/prx.ld`, `sprx/make_sprx.py` converts it to a true PRX (type
0xFFA4, SCE PPURELA relocations) and verifies it the way the loader
reads it, and the SDK's fself wraps it as `USRDIR/sabertemp.sprx`.

## Credits

by Richard (Saber). Temperature/fan lv2 calls follow the pattern
used by IRISMAN (aldostools); display stack shared with Neon Lounge.

## Community

- Discord server: https://discord.gg/kxjXMva2NG
- Discord: unosdoppleganger
