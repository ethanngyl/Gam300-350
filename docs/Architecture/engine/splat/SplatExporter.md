# `splat/SplatExporter.h` / `SplatExporter.cpp`

Converts loaded splats into other 3D file formats so they can be used in other tools. Each splat is first **baked into scene space**: the model transform is applied and faint splats are dropped. It is then written either as a splat, as one point per splat, or as a mesh of small ellipsoids that follow each Gaussian's scale and rotation. The binary writers assume a little-endian host, which is checked with a `static_assert`. It is safe to call from a worker thread; [ui/ExportDialog](../ui/ExportDialog.md) runs it on one.

## Types

| Type | Values / fields |
|---|---|
| `ExportFormat` | `GaussianPly` (3DGS, re-importable, DC colour only), `SplatFile` (antimatter15 `.splat`, 32 B per splat, for web viewers), `PointCloudPly` (coloured PLY for MeshLab, CloudCompare, Blender), `Obj` (vertex colours; mesh exports also get a `.mtl` + `.png` colour texture), `Glb` (binary glTF 2.0; mesh exports embed a colour texture), `Stl` (binary, mesh only, no colour). |
| `ExportGeometry` | `Points` (one vertex per splat) or `Mesh` (one ellipsoid per splat). |
| `ExportOptions` | `format` (default Glb), `geometry` (default Points; ignored by formats that support only one), `highDetailMesh` (false = octahedron with 8 triangles, true = icosahedron with 20), `sigmaScale` (1.5 standard deviations), `minAlpha` (0 = keep all), `opacityAwareSize` (false; mesh only, shrinks faint splats), `dropLargestPercent` (0 = off; mesh only, leaves out the biggest splats), `bakeColors` (false; mesh only, not STL: colour ellipsoids from renders of the splat). The Export dialog turns both mesh filters and `bakeColors` on by default. |
| `ExportSource` | A pointer to one model's splats in model space, plus its transform. |
| `ExportResult` | `ok`, `error`, `splatCount`, `vertexCount`, `triangleCount`, `extraFiles` (files written beside the export: an `.obj` mesh's `.mtl` and `.png`). |

## Public functions

### `ExportResult ExportSplats(const std::vector<ExportSource>&, const std::filesystem::path&, const ExportOptions&)`
Writes every source into **one** file. Transforms are baked in, so the export matches the viewport.
1. `BakeSources(sources, minAlpha)`. If nothing is left, it reports *"There are no splats to export…"*.
2. Opens a `Writer`.
3. Chooses the writer by format: `WriteGaussianPly` and `WriteSplatFile` work on splats directly. The geometry formats build a `Mesh` first; STL is forced to `Mesh` because it cannot hold points. For a mesh with either mesh filter on, `SelectMeshSplats` picks the splats first (and `splatCount` reports how many it kept); if none are left it reports *"…too faint or too large"*. With `bakeColors` (any mesh format but STL), it then bakes the kept splats' colours with [`BakeSplatColors`](SplatColorBake.md), rendering all the splats (`BakeSources(sources, 0)`, faint ones included) and passing each ellipsoid's radius as its reach. Then it calls `WritePly`, `WriteObj`, `WriteStl` or `WriteGlb`.
4. `writer.finish()`. A failure is reported as *"is the disk full?"*.
5. `std::bad_alloc` becomes an out-of-memory message with advice (raise minimum opacity, use low detail, or export points). Any other exception's `what()` becomes the error.

### `ExportFormatExtension(f)` / `ExportFormatName(f)`
Return the extension (for example `.glb`) and the display name (for example `glTF Binary (.glb)`).

### `ExportFormatSupportsPoints(f)` / `ExportFormatSupportsMesh(f)`
Points are supported by PointCloudPly, Obj and Glb. Mesh is supported by those three plus Stl.

## Internal pieces

### Shapes
- **`MakeOctahedron()`**: 6 vertices and 8 triangles.
- **`MakeIcosahedron()`**: 12 vertices built from the golden ratio, normalised, with 20 triangles.

Both wind counter-clockwise seen from outside, so face normals point outward.

### `BakeSources(sources, minAlpha)`
For each source it splits the transform's linear part into a **uniform scale** (the average column length) and a rotation (`quat_cast(linear / scale)`). That is all the editor produces; a non-uniform scale has no exact per-splat equivalent. For each splat it skips faint ones (`alpha < minAlpha`) and ones with a non-finite position (a NaN would make the `.glb` bounds invalid JSON). It then transforms the position, multiplies `scale` and `pointSize` by the scale, and pre-multiplies the rotation quaternion.

### `BuildMesh(splats, options)`
- **Points:** one position and one RGBA byte colour per splat, with no indices.
- **Mesh:** for each splat, every unit-shape vertex `u` becomes `position + R · (u ⊙ scale · sigmaScale · RadiusFactor(alpha))`. All of a splat's vertices get its colour, and the indices are offset by the splat's base vertex.
- **Textured mesh (Obj and Glb):** also calls `BuildColorTexture` and records `verticesPerSplat`, so every vertex of splat *i* uses `splatUvs[i]`.
- **Obj normals:** records each splat's thin axis (the rotation column of its smallest scale: splats are mostly flat discs lying on the surface) in `splatNormals`, and for each triangle whether its centre is on the negative side of that axis in `triangleBackSide`.

### `RadiusFactor(alpha, opacityAware)`
The multiplier on `sigmaScale` for a splat's ellipsoid. With `opacityAwareSize` on, the ellipsoid reaches to where the Gaussian's opacity `alpha · exp(−r²/2)` falls to `kVisibleAlpha` (0.05), scaled so a fully opaque splat keeps `sigmaScale`: `sqrt(ln(alpha / 0.05) / ln(1 / 0.05))`. That is 1 at alpha 1, about 0.77 at 0.3, about 0.48 at 0.1, and 0 at or below 0.05. Off, it is always 1. A solid mesh can't be see-through, so this stops faint splats from becoming opaque blobs that hide the detail behind them.

### `SelectMeshSplats(splats, options)`
Mesh exports with either filter on. It drops splats whose largest radius (`max(scale) · RadiusFactor`) is not above 0, then, with `dropLargestPercent` > 0, finds the radius at that percentile (`nth_element`) and drops every splat above it: mostly background haze and floaters.

### `ColorBytes(s)`
sRGB colour and alpha, each clamped to 0…1, converted to bytes 0…255.

### `ToQuat` / `FromQuat`
Convert between the stored (w,x,y,z) `vec4` and `glm::quat`.

### `class Writer`
A buffered `std::ofstream` that flushes every 1 MB. It provides `bytes`, `pod<T>`, `text`, and `number(float)`, `number(float, decimals)` and `number(uint64)` (all locale-independent, using `std::to_chars`). `finish()` flushes, closes and returns `!fail()`.

### Splat formats (original 3DGS coordinates)
**`UnflipPosition`** and **`UnflipRotation`** undo the loader's y flip. `F = diag(1,−1,1)` is its own inverse.
- **`WriteGaussianPly`**: header with `x y z f_dc_0..2 opacity scale_0..2 rot_0..3`, then 14 floats per splat. It applies the inverse of `splat_decode`: `f_dc = (color − 0.5)/C0`, `opacity = logit(alpha)` (alpha clamped to [1e-6, 1−1e-6]), and `scale = log(max(s, 1e-12))`.
- **`WriteSplatFile`**: the antimatter15 layout of position (3 floats), scale (3 floats), RGBA (4 bytes) and rotation w,x,y,z quantised as `q·128 + 128` (4 bytes). Splats are **sorted largest and most opaque first** (by `volume × alpha`), as web viewers expect.

### Geometry formats (engine coordinates, y up)
- **`WritePly`**: binary vertices with float xyz and uchar RGBA, plus an optional `face` element with `list uchar uint vertex_indices`.
- **`WriteObj(w, mesh, mtlFile)`**: `v x y z r g b` lines (the vertex-colour extension MeshLab reads), plus `f a b c` lines using 1-based indices. A **textured mesh** also gets `mtllib <mtlFile>`, one `vt u v` per splat (v flipped, since OBJ texture coordinates start at the bottom), two `vn` per splat (its thin axis and the opposite, from `Mesh::splatNormals`), `usemtl splats`, and `f v/vt/vn ...` faces. Each triangle uses the normal of the side of the thin axis its centre is on (`Mesh::triangleBackSide`), so a viewer lights every ellipsoid like a flat patch of surface. Without normals, Unity and Blender compute smooth ones and light each ellipsoid like a small ball, which over thousands of splats looks speckled. `ExportSplats` writes the matching `<stem>.mtl` (`ObjMaterial`: white `Kd` and `Ke`, with `<stem>.png` as both `map_Kd` and `map_Ke`; the emission keeps Blender from relighting colours that already contain the captured lighting, and importers without emission, like Unity's, use the diffuse texture) and `<stem>.png` beside the `.obj` first; `SafeFileStem` turns spaces and other characters that `mtllib`/`map_Kd` parsers split on into `_`.
- **`WriteStl`**: 80-byte header, triangle count, then for each triangle a normal (normalised cross product), three vertices and a 2-byte attribute.
- **`WriteGlb`**: glTF 2.0 binary.
  - **Textured mesh:** `TEXCOORD_0` (float2 per vertex) instead of `COLOR_0`, because glTF multiplies `COLOR_0` with the base colour texture and the colours would come out darker. The PNG is stored in the `BIN` chunk as a fourth buffer view (padded to 4 bytes) and used as the material's `baseColorTexture`, with a nearest-filter, clamp-to-edge sampler so each splat's texel stays exact.
  - **Points:** `COLOR_0` must be **linear**, so the sRGB bytes are converted through a 256-entry `SrgbToLinear` lookup table into **normalised `uint16`**, which keeps dark shades from banding. Alpha is `a·257`.
  - The JSON declares one mesh primitive, `mode 0` (points) or `4` (triangles), and an **unlit** material (`KHR_materials_unlit`), so viewers show the captured colours without relighting them. It includes position min/max bounds and buffer views for positions, colours and indices, all 4-byte aligned. The JSON is padded with spaces to a multiple of 4.
  - It refuses files larger than 4 GB (the glTF size field is `uint32`) with advice.
  - It writes the `glTF` header, the `JSON` chunk and the `BIN` chunk.
- **`SrgbToLinear(c)`**: the standard sRGB transfer function.

### Colour texture (mesh exports to OBJ and GLB)
Unity's OBJ importer ignores vertex colours, its standard shaders ignore them in `.glb` files too, and Blender only shows them with a custom material. So mesh exports carry the colours in a texture as well, which every importer applies to the material by default.
- **`BuildColorTexture(splats, splatUvs)`**: a square block of texels per splat in a square power-of-two texture (`ColorTexture`, sRGB RGB bytes, row 0 at the top). `TexelBlockSize` picks **4×4** while the texture stays within 2048 (`kUnityDefaultTextureSize`, Unity's default import size; up to 262,144 splats), otherwise 2×2 (a 1M-splat model uses 2048×2048). Each splat's UV is its block's centre, the corner its middle texels share, so bilinear filtering only reads that splat's colour. This matters for `.obj`, which can't ask for nearest filtering, so importers smooth the texture and one texel per splat bled neighbouring colours together. 4×4 also survives Unity's default **BC1/DXT1** compression, which stores each 4×4 tile as two colours and two blends of them: a tile holding four splats came out blotchy (on test323, a 95th-percentile colour error of 22/255), while a one-colour tile stays exact (4/255). Splats are sorted by a 3D **Morton code** of their position (`SpreadBits3`, 10 bits per axis) and placed along a 2D Z-order curve (`CompactEvenBits`), so each 2×2, 4×4, … group of blocks holds splats that are next to each other and smaller mipmaps blend neighbouring colours rather than random ones. A texture larger than 16384 (Unity's limit, about 67M splats) throws.
- **`EncodePng(texture)`**: a minimal PNG writer (8-bit RGB, filter 0, zlib with **stored** deflate blocks of at most 65535 bytes, Adler-32, CRC-32 per chunk). The file is larger than a compressed PNG (3 bytes per texel), but it needs no image library, so `src/splat` still builds in `lint-cpp.sh` with only glm, GLEW and happly.
