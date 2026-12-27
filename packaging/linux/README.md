# Linux build

The Linux build uses the `linux` CMake preset: Vulkan through bgfx, SDL3, OpenAL and FFmpeg.
The preset leaves out the Direct3D 11 renderer and the portable folder layout, which are Windows only.

```bash
cmake --preset linux
cmake --build build/linux --target z_generals
packaging/linux/make-appimage.sh build/linux <type 2 runtime> <mksquashfs> ZeroHourRemastered-x86_64.AppImage
```

## Included, not yet tested in a full match

The game, the Brutal AI, the menus, the map pack, the fly camera, key bindings, and the HD texture, model and
interface packs (`RemasterHD`, `RemasterModels` and `RemasterHUD` in the game folder), switched on with
`-remasterHDTextures on -remasterHDUnits on -remasterSharpHUD on`.

## Off

Everything the Direct3D 11 renderer draws: the new lighting, shadows, ambient occlusion, bloom, water, weather,
day and night, grass and the new explosions. Online play is off, as on Windows.
