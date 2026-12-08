# Ultimate Split-Screen: GOG and Proton fork

Local two-player split-screen for **LEGO Star Wars: The Complete Saga**, now working with the **GOG** version of the game and with **Wine / Proton** on Linux.

This is a fork of [JaBoyAlex/ultimate-split-screen](https://github.com/JaBoyAlex/ultimate-split-screen) (v0.1.1), which only accepted the Steam build and started the mod from a separate injector program. This fork adds GOG support and replaces the injector with a `dinput8.dll` proxy that loads the mod from inside the game, so nothing has to reach into the game process from outside.

## What this fork changes

| Area | Upstream | This fork |
| --- | --- | --- |
| Supported executables | Steam build 1017673 only | Steam build 1017673 **and the GOG executable** (see below) |
| How the mod starts | `Enable-Split.exe` injects the DLL from outside | **`dinput8.dll` proxy** loads it from inside the game |
| Wine / Proton | Unverified | Works with a DLL override (confirmed with the GOG exe under Wine) |
| Log file | `%TEMP%\TCS-Split-Prototype.log` | Written **next to the DLLs** (falls back to the temp folder) |
| Build | `build.ps1` | `build.ps1` and `build.sh` (Linux) |
| `Enable-Split.exe` | Always built | Optional (`-WithInjector` / `WITH_INJECTOR=1`) |

Supported game executables (`LEGOStarWarsSaga.exe`):

| Version | SHA-256 |
| --- | --- |
| Steam, app 32440, build 1017673 | `085688e73561c61f4619fcf1f3006c56425ca365e80ea5fc0175bab334cec671` |
| GOG | `239f6c09b73e5764ced7469f158b621ff34c9984b5b0a850fe77248add259113` |

Not verified in this fork: running the Steam build, and running on native Windows. The code paths for both are kept, but they have not been retested.

## How it works

1. **DLL proxy.** The game imports `DINPUT8.dll`. A DLL override (`dinput8=n,b`, native then builtin) makes the game load the `dinput8.dll` from its own folder first. That file forwards `DirectInput8Create` and the two COM exports to the real `dinput8.dll` in the system directory, so input behaves as before.
2. **Background thread.** When the proxy loads, it starts a thread that reads the game's code to recognise the data layout, loads `TCS-Split-Prototype.dll`, waits until the game's window and Direct3D device exist, then calls the DLL's `EnableSplit` export. It uses no `OpenProcess`, `ReadProcessMemory` or `CreateRemoteThread`, which are the calls that make the upstream injector unreliable under Wine.
3. **Checks before patching.** `EnableSplit` verifies about 30 code locations in memory and logs every one that differs (`Mismatch at 0x…`). If anything is off, it refuses to patch rather than risk corrupting the game.
4. **The GOG fix.** The GOG executable has the same code as the Steam build, but its zero-initialised data (addresses from `0x855000` up) sits **0x20 bytes higher**. The DLL tells the layouts apart by reading the DirectInput keyboard address from the game's code at `0x6da109`, shifts every affected address to match, and cross-checks seven instructions against the shifted addresses before it patches anything.

## How to use it

### Build

You need the i686 [llvm-mingw](https://github.com/mstorsjo/llvm-mingw) toolchain (see `BUILD.txt` for the exact release used upstream).

```bash
./build.sh                       # Linux; pass the compiler path as the first argument if it is not on PATH
```

```powershell
.\build.ps1 -Compiler 'C:\llvm-mingw\bin\i686-w64-mingw32-clang++.exe'    # Windows
```

Both produce `TCS-Split-Prototype.dll` and `dinput8.dll` in `build/`.

### Install

1. Copy `dinput8.dll` and `TCS-Split-Prototype.dll` into the game folder, next to `LEGOStarWarsSaga.exe`.
2. Set the DLL override `dinput8=n,b` for the game's Wine prefix:
   - **winecfg:** Libraries tab, add `dinput8`, Edit, choose "Native then Builtin".
   - **Lutris / Bottles:** add `dinput8` = `n,b` under DLL overrides.
   - **Heroic:** set the environment variable `WINEDLLOVERRIDES=dinput8=n,b`.
   - **Steam non-Steam shortcut (Proton):** launch option `WINEDLLOVERRIDES="dinput8=n,b" %command%`.
   - **Plain Wine:** `WINEDLLOVERRIDES="dinput8=n,b" wine LEGOStarWarsSaga.exe`.
3. Start the game normally. Do not run `winetricks dinput8`, which would install Microsoft's own copy.

### Play

Start a level and join Player 2 with the game's normal co-op control (a second controller). Split-screen starts once both players are human-controlled.

## Troubleshooting

The log is `TCS-Split-Prototype.log` in the game folder. Each line starts with the process ID.

| Log line | Meaning |
| --- | --- |
| No log file at all | The override did not apply, or the proxy is not in the game folder. Check with `WINEDEBUG=+loaddll` and look for a native `dinput8.dll`. |
| `dinput8 proxy loaded` | The proxy is running inside the game. |
| `Data layout: GOG` or `Steam` | The layout was recognised. |
| `Renderer not ready: …` | The game has not created its window and device yet. The line lists which part is missing. |
| `Mismatch at 0x…` | That instruction does not match what the mod expects, so this executable is not supported. |
| `Split-screen enabled` | The mod is active. |

To confirm your executable imports DirectInput 8: `strings -a LEGOStarWarsSaga.exe | grep -i dinput`.

## Notes and limits

- Upstream playtesting covered the first level and Cantina interactions. Here I tested whole first movie and Cantina and not bugs has been identified so far
- `Enable-Split.exe` is still in the source tree for Windows and is built with `-WithInjector` (`build.ps1`) or `WITH_INJECTOR=1` (`build.sh`). Its renderer wait also uses the per-build data shift.
- This fork changes source files only. No game files or upstream release binaries are distributed.

## Credits

The mod is the work of the upstream author and contributors: Alex directed the project and playtested it, and the implementation was generated by OpenAI Codex under human direction. Thanks to the [OpenSagaDev saga-pc contributors](https://github.com/opensagadev/saga-pc) for the GOG PC decompilation used as a reference. This fork adds GOG support, the Proton-compatible `dinput8.dll` loader and the Linux build script. Third-party runtime notices (`LLVM.txt`, `COPYING.*`) retain their original terms.
