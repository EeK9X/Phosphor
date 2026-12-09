# Status block for Flatline

While the filter runs in a game (Vulkan layer or Direct3D/OpenGL module), it keeps a small shared-memory block that Flatline can read to label its readings.

- Name: `Local\PhosphorStatus-<pid>`, where `<pid>` is the game's process id in decimal.
- Open: `OpenFileMappingW(FILE_MAP_READ, FALSE, name)`, then `MapViewOfFile(h, FILE_MAP_READ, 0, 0, sizeof(StatusBlock))`.
- If the open fails, Phosphor is not running in that game.

| Offset | Type | Field | Meaning |
| --- | --- | --- | --- |
| 0 | uint32 | magic | `0x534F4850` ("PHOS") |
| 4 | uint32 | version | 3 (fields from offset 48 added in 2, offset 60 in 3; older readers stay valid) |
| 8 | uint32 | pid | game process id |
| 12 | uint32 | enabled | 1 while the filter is drawing |
| 16 | float | gpuMs | average GPU time of the pass this period, -1 if unknown |
| 20 | uint32 | sourceLines | line count the filter is using |
| 24 | uint64 | frames | frames presented through the layer |
| 32 | uint32 | sequence | incremented before and after each update |
| 36 | char[12] | appVersion | Phosphor version, NUL-terminated |
| 48 | uint32 | filterOn | the user's on/off state (Ctrl+F10 or the app) |
| 52 | int32 | mask | mask in use: 0 off, 1 RGB, 2 BGR, 3 magenta-green |
| 56 | uint32 | output | 0 no swapchain yet, 1 filtered, 2 not supported (HDR or unusual format) |
| 60 | uint32 | api | 1 Vulkan, 2 Direct3D 12, 3 Direct3D 11, 4 Direct3D 10, 5 OpenGL, 6 Direct3D 9 (version 3 and later; 3-5 since Phosphor 0.4, 6 since 0.5) |

The layout is the same in 32-bit and 64-bit games.

A consistent copy is one where `sequence` is even and has the same value before and after the copy.
The block is created at the game's first present and updates once per presented frame. Flatline only needs to poll it at its own refresh rate.
