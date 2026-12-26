<div align="center">

<img src="https://s2.loli.net/2024/04/30/NJrstR1QzpoLyIT.png" alt="TaCZ Zero" width="320">

# TaCZ Bedrock Android

**Timeless and Classics Guns: Zero — Minecraft Bedrock Android Port**

![Minecraft](https://img.shields.io/badge/Minecraft-26.71-62B47A)
![Platform](https://img.shields.io/badge/Platform-Android-3DDC84)
![Architecture](https://img.shields.io/badge/Architecture-ARM64-blue)
![License](https://img.shields.io/badge/License-GPL--3.0-orange)
![Downloads](https://img.shields.io/github/downloads/RadiantByte/TACZ-Bedrock-Android/total)

[Download](https://github.com/RadiantByte/TACZ-Bedrock-Android/releases) ·
[LeviLauncher](https://github.com/LiteLDev/LeviLauncher-Android) ·
[Discord](https://discord.gg/rMgdpTFFVg)

</div>

## About

TaCZ Bedrock Android brings **Timeless and Classics Guns: Zero (TaCZ)** from Minecraft Java Edition to Minecraft Bedrock on Android. It builds on [TaCZ Bedrock](https://github.com/MRUIAW/TACZ-Bedrock) and uses a native mod for LeviLauncher alongside Minecraft behavior and resource packs.

## Features

- Up to 70 guns with 3D models, animations, and sound effects.
- Per-gun attachments and an ammo caliber indicator.
- Third-person hold, aim, fire, sprint, melee and reload animations, offhand carry, and 3D models for dropped guns.
- Two Creative Ammo Boxes. Choose one caliber on the standard box or carry the all-caliber box.
- Java TaCZ gun pack import through the MCAddon builder.
- Standing shooting targets and minecart targets.
- Pegboards and display cases for guns, attachments, and ammo.
- Group locking for connected display cases.
- Three add-on editions with different weapon catalogs.
- Native Android ARM64 support through LeviLauncher.

## Requirements

| Requirement | Details |
| --- | --- |
| Minecraft | Bedrock Edition 26.71 (1.26.71.3) |
| Platform | Android |
| Architecture | ARM64 (`arm64-v8a`) |
| Mod loader | [LeviLauncher](https://github.com/LiteLDev/LeviLauncher-Android) |
| Required files | LeviPack and one MCAddon |

## Downloads

Get the LeviPack and one add-on edition from [GitHub Releases](https://github.com/RadiantByte/TACZ-Bedrock-Android/releases).

| Edition | Guns | Catalog |
| --- | ---: | --- |
| **Light** | 16 | Smallest download |
| **Medium** | 37 | Expanded selection |
| **Heavy** | 70 | Full catalog |

All three editions use the same visual quality, animations, and effects. The smaller downloads include fewer guns and their sounds.

## Installation

1. Install [LeviLauncher](https://github.com/LiteLDev/LeviLauncher-Android).
2. Download the matching `.levipack` and one `.mcaddon` from [GitHub Releases](https://github.com/RadiantByte/TACZ-Bedrock-Android/releases).
3. Import the `.levipack` into LeviLauncher and enable the TaCZ mod.
4. **Before launching Minecraft**, open **Content Management** in LeviLauncher and import the `.mcaddon`.
5. Launch Minecraft through LeviLauncher.
6. Create or edit a world and activate the TaCZ behavior pack. Minecraft loads the matching resource pack automatically.
7. Enter the world.

### Switching Editions

Keep one edition installed at a time. Remove the existing TaCZ behavior and resource packs from Minecraft’s **Settings → Storage** before importing another edition through LeviLauncher’s **Content Management**.

> [!WARNING]
> Back up your world before switching editions. Use Heavy for worlds that already contain guns from the full catalog.

## Controls

Place a gun in your offhand to wear it. Long guns sit diagonally across your back and most pistols sit at your right hip. In **TACZ Controls**, use **Equip or stow sling** to move the selected gun into an empty offhand or return a slung gun to your inventory.

TaCZ routes its touch buttons through Minecraft's Android input handler, so you can keep using vanilla movement and action buttons while firing or aiming.

## Pegboards and Display Cases

| Action | Interaction |
| --- | --- |
| Mount an item | Use a gun, attachment, or ammo on a pegboard or an unlocked display case. |
| Rotate an item | Tap the mounted item. |
| Remove an item | Hit the occupied slot. |
| Retrieve from a pegboard | Sneak and interact with the slot using an empty hand. |
| Lock display cases | Sneak and interact with a case using an empty hand to lock its connected group. |

## Building from Source

### Prerequisites

- [xmake](https://xmake.io/)
- [Python 3.12 or newer](https://www.python.org/)
- [CMake 3.22 or newer](https://cmake.org/)
- [Ninja](https://ninja-build.org/)
- [Android NDK r28c](https://developer.android.com/ndk/downloads)

### Clone the Repository

```sh
git clone https://github.com/RadiantByte/TACZ-Bedrock-Android.git
cd TACZ-Bedrock-Android
```

### Configure and Build

```sh
xmake f -p android -a arm64-v8a -m release --ndk="/path/to/android-ndk-r28c" --ndk_sdkver=28 -y
xmake -r -y
```

Replace `/path/to/android-ndk-r28c` with your NDK installation path. Configuration downloads the pinned dependencies. The build writes the LeviPack and all three MCAddon editions to `dist/`.

### Add Java Gun Packs

Build an MCAddon from a Java TaCZ ZIP or a folder containing `gunpack.meta.json`.

```sh
python3 scripts/package.py --edition Heavy --gunpack /path/to/gunpack.zip
```

Repeat `--gunpack` for additional packs. Import the resulting MCAddon and use the matching LeviPack. The builder registers the extra Bedrock items and derives their server-side firing data from the Java pack. Pack items with a Bedrock geometry model also get third-person and dropped-item visuals. Java dependencies and Forge-only gameplay extensions are outside the importer.

## Support and Bug Reports

Ask for help and report bugs on [Discord](https://discord.gg/rMgdpTFFVg). GitHub Issues are disabled.

Include your Minecraft, LeviLauncher, and TaCZ versions, your add-on edition, your device model and Android version, and the steps to reproduce the issue. Attach a log or crash dump if available.

## Contributing

[Pull requests](https://github.com/RadiantByte/TACZ-Bedrock-Android/pulls) are open and appreciated. Test your changes and describe what changed and how you tested it. For larger changes, discuss the idea on Discord first.

## Credits

### Original Projects

| Project | Author |
| --- | --- |
| [Timeless and Classics Guns: Zero](https://github.com/MCModderAnchor/TACZ) | MCModderAnchor and contributors |
| [TaCZ Bedrock](https://github.com/MRUIAW/TACZ-Bedrock) | MRUIAW |
| [LeviLauncher Android](https://github.com/LiteLDev/LeviLauncher-Android) | LiteLDev and contributors |

### Android Port Contributors

- Rosa
- MrPokeG
- ZXW
- Kaalu

## License

The source code is licensed under the [GNU General Public License v3.0](LICENSE). The original TaCZ assets are licensed under [Creative Commons Attribution-NonCommercial-NoDerivatives 4.0 International](https://creativecommons.org/licenses/by-nc-nd/4.0/). See [NOTICE](NOTICE) for third-party licenses and attributions.

TaCZ Bedrock Android is an unofficial port independent of Mojang Studios, Microsoft, and the original TaCZ development team.
