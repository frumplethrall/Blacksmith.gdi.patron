# Blacksmith Win32 GDI Patron (`frumplethrall/Blacksmith.gdi.patron`)

The **Win32 GDI Patron (`gdi.patron`)** accelerates Windows 2D GDI windows, game launchers, config dialogs, and classic 2D surfaces through Metal 4 textures and native macOS desktop bitmap windows — so Steam launchers, patchers, and setup dialogs open and render cleanly on macOS.

- **Patron Version:** `0.1.0.1` (Minimum Blacksmith SDK: `0.4.0.0`, `sdk_abi = 1`)
- **Provides:** `driver.gdi`
- **Requires:** None (Blacksmith Forge Runtime only)
- **Category:** Windowing & Input *(Recommended)*

---

## How `gdi.patron` Works

```mermaid
flowchart LR
    WIN["Win32 Launcher / 2D Window\n(GDI BitBlt / StretchBlt / Present)"]
    ING["Shopkeep Ingress\n(wineblacksmith.so -> GDI Opcodes)"]
    GDI["gdi.patron (MH_BUNDLE)\ndriver.gdi · Surface Tracking & Rect Flushes"]
    FG["Blacksmith Forge Doorways\nforge.resource.v1 (Metal 4 Textures) · host.window.v1"]
    MAC["macOS Desktop Window or Game Frame\n(Zero-Stall BGRA8 Present)"]

    WIN --> ING
    ING --> GDI
    GDI --> FG
    FG --> MAC
```

- **Seamless Launcher-to-Game Upgrade:** Works smoothly in `BS_INGRESS_WINDOW_GDI_ONLY` mode (opening normal macOS desktop windows for game launchers without an empty black game canvas) and hands off cleanly when the game creates a 3D Vulkan/Direct3D swapchain.
- **Option A Metal 4 Resources:** Allocates surface backing strictly via `"forge.resource.v1"` opaque `bs_tex_id` handles with zero direct Metal calls.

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
