# VSL

**An unofficial Steam streaming client for the PS Vita.** Play the Steam games on your PC on the Vita, at
home or away. For playing away from home, Tailscale is built in, so the Vita needs no phone or VPN next to
it. At home, it isn't needed.

> **Status:** version 0.11, an early version. Tested on one PS Vita, mostly while playing away from home.

## What you need

- A PS Vita or PS TV with HENkaku or Ensō and VitaShell, with unsafe homebrew switched on.
- A PC with Steam, signed in, with **Settings > Remote Play > Enable Remote Play** switched on.
- For playing away from home: a free Tailscale account, and a computer at home that is always on.

## Installing it

Download `vsl.vpk` from the [releases](../../releases), copy it to the Vita and install it with VitaShell. The Vita
shows version 0.11 as 0.92.

## Playing at home

1. Start VSL on the same network as the PC. The PC shows up in the list.
2. Press Cross. The first time, type the PIN from the Vita into Steam on the PC.

| In a stream | What it does |
| --- | --- |
| L + R + Select | Steam menu |
| PS, 1 / 2 / 3 short presses | Steam menu / Steam overlay / Alt+Tab. Doesn't work on every Vita |
| PS, held | The Vita's own menu |
| L + R + Start, short | A menu with Enter, Escape, Alt+F4 and more, for messages on the PC |
| L + R + Start for a second | Ends the stream |
| Rear pad, top left / top right | LT / RT |
| Rear pad, bottom left / bottom right | Left / right stick click |
| Front screen | Mouse. Ignored while buttons or sticks are in use |

In the settings, the front screen can also work like the touch pad of a laptop, at three speeds, or be off.
In a game that hides the pointer, only a tap counts, so that a stray touch doesn't swing the camera.

The rear pad only reacts in four small zones around its middle. Settings can make them larger or turn them off.

Triangle on the computer list opens the settings, where every button can be changed. 960 x 544 at
5 Mbit/s is a good start, and 1280 x 720 at 60 frames per second has also run well. On a weak connection, choose 1 or 2 Mbit/s, or the controls get lost behind the picture.

## Playing away from home

Steam ignores searches from Tailscale addresses, so a small script on another computer at home, the hub,
passes them on. A Raspberry Pi will do. It must not be the PC that runs Steam.

1. On the hub, with Tailscale and Python 3 installed, check that Steam answers. Use the PC's address on
   your home network:

   ```sh
   python3 hub/vitalink.py --test 192.168.1.50
   ```

2. Put the same address in `hub/vitalink.service`, on the `ExecStart` line, and install the service:

   ```sh
   sudo install -m 755 hub/vitalink.py /usr/local/bin/vitalink.py
   sudo cp hub/vitalink.service /etc/systemd/system/
   sudo cp hub/90-vitalink.conf /etc/sysctl.d/
   sudo sysctl --system
   sudo systemctl daemon-reload
   sudo systemctl enable --now vitalink
   ```

3. On the Vita, press Square on the computer list. The first time, scan the code with your phone and sign
   in to Tailscale.
4. The PC appears with "Away from home" next to its name. Press Cross.

Steam uses the same network port as the script, so close it on the hub. The script serves one Vita at a
time. Restart the service to switch to another one.

## Building it

On Linux, or WSL on Windows, with [VitaSDK](https://vitasdk.org) and [Rust](https://rustup.rs):

```sh
sudo apt install cmake git make patch
vdpm install mbedtls libvita2d opus
rustup toolchain install 1.97.0 --component rust-src
./setup.sh
./build.sh
```

`tests/run.sh` runs the app on a PC, against a pretend Steam computer. It needs `gcc`, `pkg-config`,
`libopus-dev`, `libmbedtls-dev` and `libfreetype-dev`. `tools/artwork.py` draws the icon and the background.

## Every controller is player 1

Many single-player games only listen to the first controller. If other pads are plugged into the PC, the
Vita may not get that place. `pc-addon` builds a DLL that merges all controllers into the first one:

```sh
sudo apt install gcc-mingw-w64-i686
cd pc-addon
i686-w64-mingw32-gcc -O2 -shared -static -s -o xinput1_3.dll anypad.c anypad.def -Wl,--enable-stdcall-fixup -luser32
```

Copy `xinput1_3.dll` next to the game's `.exe`, and delete it to undo. It works only for 32-bit games
that load `xinput1_3.dll`. **Use it for single-player games only.** Anti-cheat software may treat it as a
cheat.

## Known issues

- Away from home, the connection can drop. It once stopped for about a minute and a half while the Vita's Wi-Fi
  was at full signal. The app then reconnected by itself. The cause isn't known yet.
- Short presses of the PS button do nothing on some consoles. L + R + Select opens the Steam menu instead.

## If something goes wrong

- **The PC isn't listed at home:** check that Remote Play is on, and that the router lets Wi-Fi devices
  see each other.
- **The PC isn't listed away from home:** run `journalctl -u vitalink` on the hub. It prints a line when
  the Vita searches and another when Steam answers.
- **The Vita's own Wi-Fi drops during a stream:** the log has lines that begin with `Wi-Fi:`, with the console's
  reason. If a Wi-Fi plugin is installed, try once without it.
- **Something else:** the log is `ux0:data/vsl/log.txt`.

`ux0:data/vsl/settings.txt` holds the keys of your paired computers, and the `tailscale` folder
next to it holds your sign-in. Don't share either of them. If the Vita is lost, remove `vsl-vita`
in the Tailscale admin page.

## Licences

VSL is under the MIT licence in [LICENSE](LICENSE), except for `src/ihs` and the ihslib patch,
which are under LGPL-3.0 like ihslib itself. ihslib is built into the app: to use your own version of it,
replace `third_party/ihslib` and build again. See [CREDITS.md](CREDITS.md) for everything this builds on, and
[THIRD-PARTY-LICENSES.txt](THIRD-PARTY-LICENSES.txt) for the licence texts.

Steam and Remote Play are trademarks of Valve Corporation. PlayStation and PS Vita are trademarks of Sony
Interactive Entertainment. Tailscale is a trademark of Tailscale Inc. This project is not affiliated with
any of them.
