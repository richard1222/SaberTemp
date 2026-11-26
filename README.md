# SaberTemp

SaberTemp v1.00 - by Richard (Saber)

WHAT IT IS
SaberTemp is a stability tester for overclocked PS3s. Overclocking with Evilnat is easy - knowing whether your overclock is actually stable and safe is the hard part. SaberTemp answers that: it stresses your console while watching its temperatures, and tells you whether your clocks held up.

WHAT IT DOES
- Timed stress test (5 / 10 / 15 / 30 minutes): loads the CPU and GPU hard while sampling CPU and RSX temperatures and fan speed every second.
- Live test screen: current and peak temperatures, elapsed time, and the overclock values being tested, read from your own overclock.txt.
- Safety ceilings: warns as temperatures approach the limit and automatically stops the test if either sensor gets too hot - the test protects the console instead of cooking it.
- Verdict + log: every run ends with a result (completed / stopped by you / aborted for temperature) and is written to a log, so you can compare runs - before and after a repaste, or at different clock speeds.
- Live dashboard the rest of the time: CPU/RSX temperatures, fan speed, hard drive space, firmware/CFW, uptime, IP address, and resolution at a glance.

WHY IT'S BETTER
- Booting to the XMB proves nothing - an overclock can idle fine and still crash or overheat under real load. SaberTemp puts the load on and watches what matters.
- Peaks, not guesses: you see the hottest your CPU and RSX actually got during the run, not one snapshot.
- Built for overclockers: it reads your overclock.txt and shows exactly which clocks each run tested.

Requirements: PS3 with CFW or HEN. Made for overclocked consoles (for example an Evilnat overclock); useful on stock clocks too.

## Build

PSL1GHT + SDL2 (family stack, same as Controller Tester).

```
make pkg        # builds saber_temp.pkg
make host-test  # host-side unit tests for the pure logic
```

The companion game-session logger plugin lives in `sprx/` and is
built separately when the SDK's PRX support is available; the app
bundles it as `USRDIR/sabertemp.sprx` when present.

## Credits

by Richard (Saber). Temperature/fan lv2 calls follow the pattern
used by IRISMAN (aldostools); display stack shared with Neon Lounge.
