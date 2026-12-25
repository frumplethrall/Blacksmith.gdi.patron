# Blacksmith Win32 GDI Patron (`frumplethrall/Blacksmith.gdi.patron`)

[![Latest Release](https://img.shields.io/github/v/release/frumplethrall/Blacksmith.gdi.patron?display_name=tag&label=Release)](https://github.com/frumplethrall/Blacksmith.gdi.patron/releases/latest)

**Blacksmith Win32 GDI Patron (`gdi.patron`)** accelerates Windows 2D GDI windows, game launchers, patchers, and configuration dialogs through [Blacksmith Forge](https://github.com/frumplethrall/Blacksmith.forge)'s Metal 4 resource pipeline and native macOS desktop windows.

Built strictly against the [Blacksmith SDK](https://github.com/frumplethrall/Blacksmith.sdk) with zero direct Metal or AppKit calls, `gdi.patron` allows 2D Win32 launchers to open as standard macOS desktop windows without spawning an empty 3D canvas and hands off cleanly once a title creates a Vulkan or Direct3D swapchain.

- **Capabilities Provided:** `driver.gdi`
- **Dependencies:** Standalone (requires no other Patron)
- **License:** [MIT License](LICENSE)

---

## How It Works

```mermaid
flowchart LR
    Win["Win32 Launcher / 2D Window\n(GDI BitBlt · StretchBlt · Present)"]
    Ing["Shopkeep Ingress\n(Guest GDI Channel)"]
    GDI["gdi.patron (MH_BUNDLE)\nSurface Tracking & Dirty-Rect Flushes"]
    Forge["Blacksmith Forge\nResource & Window Doorways"]
    Mac["macOS Desktop Window or Game Frame\n(Metal 4 Backed Present)"]

    Win --> Ing
    Ing --> GDI
    GDI --> Forge
    Forge --> Mac
```

- **Launcher-to-Game Handoff:** Operates standalone for 2D GDI-only processes such as storefront launchers and setup utilities, then yields cleanly to the 3D presentation path when a graphics swapchain initializes.
- **Sealed Resource Ownership:** Allocates and updates all surface backing strictly through Forge's sealed C23 resource and window doorways with zero direct Apple framework linkage.

---

## Installing (Players)

- **Recommended (1-Click):** Open [Blacksmith](https://github.com/frumplethrall/Blacksmith) → **03 PATRONS** → install **Blacksmith Win32 GDI Patron**.
- **Manual:** Download `gdi.patron.zip` from [Releases](https://github.com/frumplethrall/Blacksmith.gdi.patron/releases), unzip `gdi.patron`, and drop it into `~/Library/Application Support/Blacksmith/Patrons/`.

---

## Building, Auditing & Testing (Developers)

Built strictly against an installed **[Blacksmith SDK](https://github.com/frumplethrall/Blacksmith.sdk)** (`BLACKSMITH_SDK`, default `~/Library/Application Support/Blacksmith/SDK`):

```sh
make          # build signed build/gdi.patron (MH_BUNDLE)
make audit    # verify MH_BUNDLE, 1 export, 0 frameworks, 0 globals, deep codesign
make test     # run GDI surface flush & blit GPU tests (MTL_DEBUG_LAYER=1)
make release  # stage verified Release Build/Patrons/gdi.patron
make install  # install into ~/Library/Application Support/Blacksmith/Patrons/
```

---

## Valid Source & Releases

Ships a verified `blacksmith-source.json` (`kind = "patron"`) stamped with live SHA-256 checksums on every GitHub Release for one-click updates in Blacksmith.
