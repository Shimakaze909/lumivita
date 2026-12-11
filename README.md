# LumiVita

PS Vita LED controller — Live Area app + kernel plugin for the
PS button LED and game card LED.

## Files

- `lumivita.skprx` — kernel plugin (pattern engine, polls command file)
- `LumiVita.vpk`  — Live Area app (preset picker)
- `app-ui/`       — source of LumiVita UI (`LUMIVITA2`), the touch interface

## Building the UI app

Needs VitaSDK and CMake 3.10+:

```
cd app-ui
VITASDK=/path/to/vitasdk ./build.sh
```

Produces `app-ui/build/vita_lumivita.vpk`, a second bubble (`LUMIVITA2`)
that sits alongside the original app without displacing it.

## Install

1. Copy `lumivita.skprx` to `ux0:tai/` (or `ur0:tai/`) on the memory card
   (VitaShell -> FTP, or USB connection + copy in VitaShell).
2. Edit your taiHEN `config.txt` (`ux0:tai/config.txt` or `ur0:tai/config.txt`
   — whichever your setup uses) and add under `*KERNEL`:

   ```
   *KERNEL
   ux0:tai/lumivita.skprx
   ```

3. Reboot the Vita (or restart HENkaku).
4. Install `LumiVita.vpk` with VitaShell (L -> select vpk -> install).

## Use

- Open **LumiVita** from the Live Area.
- Pick a **target**: PS button / cart slot / both.
- Tap a **preset** to apply instantly.
- **START** quits the app — the LED pattern keeps running.
  Relaunch the app anytime to see/change the current state.

## Presets

| Pattern  | What it does                        |
|----------|-------------------------------------|
| Stock    | hands control back to the system    |
| Off      | LED(s) forced dark                  |
| Solid    | LED(s) forced on                    |
| Blink    | ~1s on/off cycle                    |
| Fast     | quick pulse (~240ms cycle)          |
| Strobe   | rapid strobe (~160ms cycle)         |
| Heartbeat| lub-dub then pause                  |
| Double   | two quick blinks then pause         |
| SOS      | morse ... --- ...                   |

## How it works

The app writes `ux0:data/lumivita/cmd.bin` (16-byte struct, atomic
tmp+rename). The kernel plugin polls it every 100ms and drives
GPIO port 0 pin 7 (PS button) / pin 6 (cart LED) with a 10ms
timing engine.

The command file persists across reboots — your last preset is
remembered. Any other homebrew can also write the same file to
control the LEDs (that's the notification-hook path for later).

## Notes / limitations

- Only works on OLED (PCH-1000/11xx) pinout; verify on hardware.
- "Stock" releases GPIO control; the system may leave the LED in
  its last state until the next system event.
- LED keeps its pattern during gameplay; pressing PS button to
  standby freezes the engine with everything else.
