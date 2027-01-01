# MiniHub applications (products)

**Each `application/<name>/` directory is a product** (product name = folder name). Shared Core: [`components/`](../components/).

| Product | Path | Summary |
|---------|------|---------|
| **minihub** | [`minihub/`](minihub/) | Generic Host. Ethernet-oriented by default; optional LCD — see [minihub/README.md](minihub/README.md). Select: `-app minihub`. |
| **minihub_lcd** | [`minihub_lcd/`](minihub_lcd/) | LCD-only Host (Ethernet is mutually exclusive with the RGB LCD). Multi-board via `configs/sdkconfig/variants/` — see [minihub_lcd/README.md](minihub_lcd/README.md). Select: `-app minihub_lcd`. |

```bash
./tools/build_firmware.py -app minihub build
./tools/build_firmware.py -app minihub_lcd build
```
